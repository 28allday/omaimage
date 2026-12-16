"""Offline SAM 3 worker. One immutable preview at a time, bounded JSON on stdin."""
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import sys

os.environ.update(HF_HUB_OFFLINE="1", HF_HUB_DISABLE_TELEMETRY="1", HF_HUB_DISABLE_PROGRESS_BARS="1",
                  HF_HUB_DISABLE_IMPLICIT_TOKEN="1", TOKENIZERS_PARALLELISM="false", TRANSFORMERS_VERBOSITY="error")


def verify(directory):
    manifest = json.loads(Path(__file__).with_name("sam3.json").read_text())
    files = manifest["files"]
    if directory.is_symlink() or {f.name for f in directory.iterdir()} != set(files):
        raise ValueError("Unexpected SAM 3 model directory.")
    for name, entry in files.items():
        path = directory / name
        if path.is_symlink() or not path.is_file() or path.stat().st_size != entry["bytes"]:
            raise ValueError("Invalid SAM 3 file.")
        with path.open("rb") as stream:
            if hashlib.file_digest(stream, "sha256").hexdigest() != entry["sha256"]:
                raise ValueError("Invalid SAM 3 checksum.")


class PromptError(Exception):
    """An editable request failed. Keep the worker and the previous preview."""


def validate(request):
    text = request.get("text", "")
    points, boxes = request.get("points", []), request.get("boxes", [])
    if not isinstance(text, str) or len(text) > 128 or (text and not text.strip()):
        raise PromptError("Enter a short object description.")
    if not isinstance(points, list) or not isinstance(boxes, list) or len(points) + len(boxes) > 64 or len(boxes) > 16:
        raise PromptError("Too many points or boxes.")
    for rows, columns in ((points, 3), (boxes, 4)):
        for row in rows:
            if (not isinstance(row, list) or len(row) != columns or
                    not all(type(x) in (int, float) and 0 <= x <= 1 for x in row)):
                raise PromptError("Keep selection guides inside the image.")
    if any(p[2] not in (0, 1) for p in points) or any(x >= r or y >= b for x, y, r, b in boxes):
        raise PromptError("Check the selection guides.")
    if not text and not boxes and not any(p[2] for p in points):
        raise PromptError("Click inside the object first.")
    return text, points, boxes


def relevant(points, box, multiple):
    if not multiple:
        return points
    x, y, r, b = box
    return [p for p in points if not p[2] or (x <= p[0] <= r and y <= p[1] <= b)]


def choose_device():
    if os.environ.get("OMA_GPU_BACKEND", "").lower() == "cpu":
        return "cpu", "CPU"
    try:
        # PyTorch exposes ROCm devices through its CUDA-compatible API.
        if torch.cuda.is_available():
            if not torch.version.hip:
                return "cuda", "CUDA"
            # HIP also enumerates adapters for which the wheel has no kernels.
            # Launching even a single kernel there can abort the worker.
            targets = {name.split(":")[0] for name in torch.cuda.get_arch_list()}
            compatible = []
            for index in range(torch.cuda.device_count()):
                props = torch.cuda.get_device_properties(index)
                if props.gcnArchName.split(":")[0] in targets:
                    compatible.append((props.total_memory, -index))
            if compatible:
                torch.cuda.set_device(-max(compatible)[1])
                return "cuda", "ROCm"
        if hasattr(torch, "xpu") and torch.xpu.is_available():
            return "xpu", "XPU"
    except (RuntimeError, OSError, AttributeError):
        # A missing driver should still allow the CPU implementation to run.
        pass
    return "cpu", "CPU"


class Session:
    def __init__(self, directory):
        # Hash the checkpoint concurrently with importing the runtime, before
        # any model or tokenizer reads its contents.
        global torch
        with ThreadPoolExecutor(max_workers=1) as pool:
            checked = pool.submit(verify, directory)
            import torch
            from transformers import Sam3Model, Sam3Processor, Sam3TrackerModel
            checked.result()
        self.device, self.backend = choose_device()
        torch.set_num_threads(min(8, os.cpu_count() or 1) if self.device == "cpu" else 2)
        if self.backend == "CUDA":
            # Avoid multi-second cuDNN setup on the first click.
            torch.backends.cudnn.enabled = False
            torch.backends.cuda.matmul.fp32_precision = "tf32"
        self.processor = Sam3Processor.from_pretrained(directory, local_files_only=True)
        self.size = self.processor.image_processor.size.height

        def load(kind):
            model, info = kind.from_pretrained(directory, local_files_only=True, use_safetensors=True,
                                               output_loading_info=True)
            if info.get("missing_keys") or info.get("mismatched_keys") or info.get("error_msgs"):
                raise RuntimeError("Incomplete SAM 3 checkpoint.")
            return model.eval()

        self.tracker = load(Sam3TrackerModel)
        self.detector = load(Sam3Model)
        # Both heads use exactly the same weights from the checkpoint. Their
        # feature pyramids differ, so cache those separately for the draft.
        self.detector.vision_encoder.backbone = self.tracker.vision_encoder.backbone
        try:
            self.tracker.to(self.device)
            self.detector.to(self.device)
        except RuntimeError:
            self.use_cpu()
        self.release()

    def release(self):
        self.pixels = self.embedding = self.vision = self.concept = None
        if self.device != "cpu":
            getattr(torch, self.device).empty_cache()

    def use_cpu(self):
        self.release()
        self.tracker.cpu()
        self.detector.cpu()
        self.release()
        self.device, self.backend = "cpu", "CPU"
        torch.set_num_threads(min(8, os.cpu_count() or 1))

    def predict(self, request):
        try:
            return self.run(request)
        except (RuntimeError, NotImplementedError):
            if self.device == "cpu":
                raise
        # A driver may accept the model yet lack a required operator or
        # enough memory for this photo. Discard any partial embeddings.
        self.use_cpu()
        return self.run(request)

    def open_photo(self):
        from PIL import Image
        with Image.open("source.ppm", formats=["PPM"]) as photo:
            self.width, self.height = photo.size
            if self.width * self.height > 32_000_000 or max(photo.size) > 32768:
                raise ValueError("Invalid preview dimensions.")
            self.pixels = self.processor(images=photo.convert("RGB"), return_tensors="pt").pixel_values.to(self.device)

    def decode(self, points, boxes=None, seed=None):
        args = {}
        count = len(boxes) if boxes else 1
        if points:
            args["input_points"] = torch.tensor([[[p[:2] for p in points]] * count], device=self.device,
                                                 dtype=torch.float32) * self.size
            args["input_labels"] = torch.tensor([[[p[2] for p in points]] * count], dtype=torch.long, device=self.device)
        if boxes:
            args["input_boxes"] = torch.tensor([boxes], device=self.device, dtype=torch.float32) * self.size
        if seed is not None:
            args["input_masks"] = seed[None, None]
        output = self.tracker(image_embeddings=self.embedding, multimask_output=not boxes and seed is None, **args)
        return output.pred_masks[0].flatten(0, 1), output.iou_scores[0].flatten()

    def track(self, points, box=None, seed=None):
        if self.embedding is None:
            self.embedding = self.tracker.get_image_embeddings(self.pixels)
        candidates, scores = self.decode(points, [box] if box else None, seed)
        if box:
            # A tight rectangle can pick a small patch of background at its
            # edge. Decode extra proposals with context, reusing the image
            # embedding. The center is a candidate guide, never a user click.
            x0, y0, x1, y1 = box
            dx, dy = x1 - x0, y1 - y0
            context = [[max(0, x0 - dx * pad), max(0, y0 - dy * pad),
                        min(1, x1 + dx * pad), min(1, y1 + dy * pad)] for pad in (0, .05, .1)]
            hints = points if any(p[2] for p in points) else points + [[(x0 + x1) / 2, (y0 + y1) / 2, 1]]
            extra, confidence = self.decode(hints, context)
            candidates = torch.cat((candidates, extra))
            scores = torch.cat((scores, confidence))
        if len(candidates) == 1:
            return candidates[0]
        # Prefer the highest-confidence interpretation that agrees with the
        # user's positive and negative clicks, avoiding a whole-frame mask.
        h, w = candidates.shape[-2:]
        x = [min(w - 1, int(p[0] * w)) for p in points]
        y = [min(h - 1, int(p[1] * h)) for p in points]
        labels = torch.tensor([p[2] for p in points], device=self.device, dtype=torch.bool)
        masks = candidates > 0
        conflicts = (masks[:, y, x] != labels).sum(1)
        coverage = masks.float().mean((-2, -1))
        quality = scores - 2 * (conflicts + ((coverage == 0) | (coverage >= .998)))
        if box:
            # Compare the horizontal and vertical spans with the original
            # box. Thin objects can span it without filling its interior.
            def overlap(span, low, high):
                location = (torch.arange(span.shape[1], device=span.device) + .5) / span.shape[1]
                guide = (location >= low) & (location < high)
                return (span & guide).sum(1) / (span | guide).sum(1).clamp_min(1)

            quality += .25 * (overlap(masks.any(1), x0, x1) + overlap(masks.any(2), y0, y1))
        return candidates[quality.argmax()]

    def find(self, text):
        if self.concept is not None and self.concept[0] == text:
            return self.concept[1]
        if len(self.processor.tokenizer(text)["input_ids"]) > 32:
            raise PromptError("Try a shorter description, such as red car.")
        if self.vision is None:
            self.vision = self.detector.get_vision_features(self.pixels)
        inputs = self.processor(text=text, return_tensors="pt").to(self.device)
        output = self.detector(vision_embeds=self.vision, **inputs)
        scores = output.pred_logits[0].sigmoid() * output.presence_logits[0].sigmoid()
        keep = scores > .5
        masks = output.pred_masks[0][keep]
        if not len(masks):
            raise PromptError("No match. Your preview is unchanged. Try a shorter description or draw a box.")
        self.concept = text, masks
        return masks

    def refine_matches(self, masks, points):
        if not points:
            return masks.amax(0)
        # Associate each click with the nearest matching instance. An edit to
        # one person must not erase the other people found by the same phrase.
        h, w = masks.shape[-2:]
        groups = {}
        for p in points:
            x, y = min(w - 1, int(p[0] * w)), min(h - 1, int(p[1] * h))
            distance = ((torch.arange(h, device=self.device)[:, None] - y) * (self.height / h)) ** 2
            distance = distance + ((torch.arange(w, device=self.device) - x) * (self.width / w)) ** 2
            index = int(torch.where(masks > 0, distance, torch.inf).amin((-2, -1)).argmin())
            groups.setdefault(index, []).append(p)
        result = masks.clone()
        for index, prompts in groups.items():
            seed = masks[index]
            # A positive click on a face must not shrink a selected person to
            # their face. Add the foreground first, then apply exclusions.
            positive = [p for p in prompts if p[2]]
            negative = [p for p in prompts if not p[2]]
            if positive:
                seed = torch.maximum(seed, self.track(positive, seed=seed))
            if negative:
                seed = torch.minimum(seed, self.track(negative, seed=seed))
            result[index] = seed
        return result.amax(0)

    def run(self, request):
        from PIL import Image
        text, points, boxes = validate(request)
        ignored = False
        with torch.inference_mode():
            if self.pixels is None:
                self.open_photo()
            if request.get("action") == "guided" and boxes and points:
                guess = self.track([], boxes[0])
                h, w = guess.shape
                x = [min(w - 1, int(p[0] * w)) for p in points]
                y = [min(h - 1, int(p[1] * h)) for p in points]
                if int((guess[y, x] > 0).sum()) * 4 < len(points) * 3:
                    boxes = []
                    ignored = True
            if text:
                logits = self.refine_matches(self.find(text), points)
            elif boxes:
                results = [self.track(relevant(points, box, len(boxes) > 1), box) for box in boxes]
                logits = torch.stack(results).amax(0)
            else:
                logits = self.track(points)
            if not torch.isfinite(logits).all():
                raise RuntimeError("Invalid SAM 3 output.")
            # Threshold only after resampling the signed logits to the original
            # document resolution. Qt applies paint, inversion and area union.
            full = torch.nn.functional.interpolate(logits[None, None].float().cpu(), size=(self.height, self.width),
                                                   mode="bilinear", align_corners=False)[0, 0]
            mask = (full > 0).byte()
            count = int(mask.sum())
            if not count:
                raise PromptError("No outline found. Try another point, box or description.")
            if count >= mask.numel() * .998:
                raise PromptError("The outline covers the whole image. Try a tighter box or exclude a point.")
            Image.fromarray(mask.mul_(255).numpy()).save("sam3.pgm", format="PPM")
        return {"ok": True, "ignoredBox": ignored}


def main():
    session = Session(Path(sys.argv[1]))
    if sys.argv[2:] == ["--check"]:
        name = "" if session.device == "cpu" else getattr(torch, session.device).get_device_name()
        print("Verified SAM 3 text and tracker models on", session.backend, name)
        return
    while line := sys.stdin.buffer.readline(32769):
        if not line.endswith(b"\n") or len(line) > 32768:
            raise ValueError("Invalid selection request.")
        request = json.loads(line)
        if request == {"release": True}:
            session.release()
            continue
        try:
            response = session.predict(request)
        except PromptError as error:
            response = {"error": str(error)}
        response["backend"] = session.backend
        print(json.dumps(response), flush=True)


if __name__ == "__main__":
    main()
