"""OmaImage's private bridge to the installed local image recipes.

Only 'install' can request setup. User text, images and the local API key
never travel in command arguments, diagnostics or model-list responses.
"""
import base64
import http.client
import json
import os
from pathlib import Path
import re
import signal
import stat
import subprocess
import sys
import time

CLI = ("/usr/bin/omarchy", "models")
LIMIT = 24 * 1024 * 1024
cancelled = False


class Failure(Exception):
    pass


def notify(**values):
    try:
        print(json.dumps(values), flush=True)
    except BrokenPipeError:
        # The editor may exit while an interrupted job is draining.
        stop()


def command(*args, timeout=25):
    try:
        return subprocess.run([*CLI, *args], stdin=subprocess.DEVNULL, capture_output=True,
                              timeout=timeout, check=True).stdout
    except FileNotFoundError:
        raise Failure("Install omarchy-local-ai to use image recipes.")
    except (subprocess.CalledProcessError, subprocess.TimeoutExpired) as exc:
        if getattr(exc, "returncode", 0) == 127:
            raise Failure("Install omarchy-local-ai to use local image models.")
        if args[0] == "use" and getattr(exc, "returncode", 0) == 126:
            raise Failure("Package installation was cancelled. Choose Install to try again.")
        if args[0] == "start":
            raise Failure("Could not start this model. Check free GPU memory and the model manager.")
        if args[0] == "use":
            raise Failure("Setup could not start. Check disk space and the model manager.")
        raise Failure("Could not read local models. Check the model manager.")


def recipes():
    result = []
    for row in json.loads(command("list", "--json")):
        ident = row.get("id", "")
        if (row.get("kind") != "image" or not row.get("available") or
                not re.fullmatch(r"sdcpp(?:-[a-z0-9-]+)?", row.get("runtime", "")) or
                not re.fullmatch(r"[a-z0-9][a-z0-9._-]{0,120}", ident)):
            continue
        installed = bool(row.get("installed"))
        if (row.get("retired") or row.get("experimental")) and not installed:
            continue
        result.append(dict(id=ident, name=row["name"][:100], edit=bool(row.get("edit")),
                           installed=installed, vulkan=row["runtime"] == "sdcpp", best=bool(row.get("best")), active=bool(row.get("active")),
                           gib=round(float(row.get("download_gib") or 0), 1)))
    return sorted(result, key=lambda m: (not m["installed"], not m["active"], not m["best"], m["name"]))


def catalog():
    rows = recipes()
    if not rows:
        return rows
    try:
        states = json.loads(command("status", "--json"))["models"]
    except (Failure, ValueError, KeyError, TypeError):
        return rows
    if not isinstance(states, dict):
        return rows
    for row in rows:
        status = states.get(row["id"], {})
        if not isinstance(status, dict) or status.get("kind") != "image":
            continue
        if row["installed"]:
            if type(status.get("fits")) is bool:
                row["fits"] = status["fits"]
                if not row["fits"]:
                    row["reason"] = fit_problem(status)
            continue
        if status.get("unit") != "installing":
            continue
        progress = status.get("install") or {}
        if not isinstance(progress, dict):
            progress = {}
        row["failed"] = bool(status.get("error")) or progress.get("phase") == "failed"
        row["pending"] = not row["failed"]
        total = progress.get("total_bytes", 0)
        done = progress.get("done_bytes", 0)
        if isinstance(total, int) and total > 0 and isinstance(done, int):
            row["percent"] = max(0, min(100, 100 * done // total))
    return rows


def lookup(ident):
    for row in recipes():
        if row["id"] == ident:
            return row
    raise Failure("This image model is unavailable on this computer. Refresh the model list.")


def fit_problem(spec):
    if spec.get("fit_reason") == "Not enough memory":
        return "There is too little free memory for this model."
    return "This model cannot run on the current device."


def status(ident, require_fit=True):
    spec = json.loads(command("status", "--json"))["models"].get(ident, {})
    port = spec.get("port")
    if (spec.get("recipe") != ident or spec.get("kind") != "image" or type(spec.get("fits")) is not bool or
            type(port) is not int or not 1024 <= port <= 65535 or
            spec.get("endpoint") != f"http://127.0.0.1:{port}/v1"):
        raise Failure("No compatible local image service was found.")
    if require_fit and not spec["fits"]:
        raise Failure(fit_problem(spec))
    return spec


def check_runtime(spec):
    # Starting the service repairs a missing container by pulling it. A preview
    # should use only what is already on disk, even after a cache clean.
    image = spec.get("image")
    if not isinstance(image, str) or not re.fullmatch(r"[a-z0-9][a-z0-9./:_-]{0,240}@sha256:[0-9a-f]{64}", image):
        raise Failure("Check the image runtime in the model manager before previewing.")
    try:
        probe = subprocess.run(["/usr/bin/podman", "image", "exists", image],
                               stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=15)
    except (OSError, subprocess.TimeoutExpired):
        raise Failure("Cannot check the local image runtime. Check Podman and the model manager.")
    if probe.returncode == 1:
        raise Failure("The image runtime is missing. Restore it in the model manager, then refresh.")
    if probe.returncode:
        raise Failure("Cannot open the local image runtime. Check Podman and the model manager.")


def local_key():
    path = Path.home() / ".config/omarchy/agent-local/key"
    with os.fdopen(os.open(path, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK)) as f:
        info = os.fstat(f.fileno())
        if (not stat.S_ISREG(info.st_mode) or info.st_uid != os.getuid() or info.st_mode & 0o077 or
                info.st_size > 4096):
            raise Failure("Check permissions on the local model key.")
        value = f.read(4096).strip()
    if not value or not value.isprintable():
        raise Failure("Check the local model setup.")
    return value


def request(port, path, key=None, body=None):
    # Fixed numeric loopback. No system proxies, redirects, poll URLs or
    # credentials returned by a service are used.
    conn = http.client.HTTPConnection("127.0.0.1", port, timeout=15)
    headers = {"Content-Type": "application/json"}
    if key is not None:
        headers["Authorization"] = "Bearer " + key
    try:
        conn.request("GET" if body is None else "POST", "/sdcpp/v1/" + path,
                     None if body is None else json.dumps(body).encode(), headers)
        response = conn.getresponse()
        if key is None:
            if response.status not in (401, 403):
                raise Failure("The local service did not require authentication.")
            return
        if response.status == 429:
            raise Failure("The local image model is busy. Try again shortly.")
        if response.status not in (200, 202):
            raise Failure(f"The local model rejected the request (HTTP {response.status}).")
        payload = response.read(LIMIT + 1)
        if len(payload) > LIMIT:
            raise Failure("The local model returned an oversized result.")
        return json.loads(payload)
    finally:
        conn.close()


def picture(name):
    return base64.b64encode(Path(name).read_bytes()).decode("ascii")


def parameters(job):
    action = job["operation"]
    body = dict(width=job["width"], height=job["height"], seed=job["seed"], batch_count=1,
                prompt=job["prompt"], output_format="png", embed_image_metadata=False)
    if action in ("extend", "edit"):
        body["ref_images"] = [picture("source.png")]
        if action == "extend" or job["selection"]:
            body.update(init_image=picture("context.png") if action == "extend" else body["ref_images"][0],
                        mask_image=picture("mask.png"), strength=1.0)
    return body


def render(port, job):
    request(port, "models/status")
    key = local_key()
    if request(port, "models/status", key).get("state") != "ready":
        raise Failure("The local model is still loading. Try again shortly.")
    if cancelled:
        return
    reply = request(port, "img_gen", key, parameters(job))
    if not re.fullmatch(r"job_[a-zA-Z0-9_-]{1,96}", reply.get("id", "")):
        raise Failure("The local service returned an invalid job.")
    path = "jobs/" + reply["id"]
    done = False
    previous = None
    try:
        while not cancelled:
            info = request(port, path, key)
            if info.get("id") != reply["id"] or info.get("kind") != "img_gen":
                raise Failure("Unexpected local image response.")
            if info["status"] in ("failed", "cancelled"):
                done = True
                raise Failure("Generation stopped. Check available memory or try another model.")
            if info["status"] == "completed":
                done = True
                image = info["result"]["images"][0]["b64_json"]
                Path("result.png").write_bytes(base64.b64decode(image, validate=True))
                return
            progress = info.get("progress") or {}
            stage = progress.get("stage", info["status"])
            message = {"queued": "Waiting for the model…", "conditioning": "Reading the prompt…",
                       "vae_encode": "Reading the image…", "vae_decode": "Decoding the image…",
                       "encoding": "Finishing preview…"}.get(stage, "Generating locally…")
            if stage == "sampling" and progress.get("total"):
                message = "Generating locally · step %d of %d" % (progress.get("completed") or 0, progress["total"])
            if message != previous:
                notify(progress=message)
                previous = message
            time.sleep(.3)
    finally:
        if not done:
            # A running job acknowledges cancellation before the GPU has
            # reached a sampling checkpoint. Keep the hold until it drains.
            state = request(port, path + "/cancel", key, {})
            limit = time.monotonic() + 90
            while state.get("status") not in ("completed", "cancelled", "failed") and time.monotonic() < limit:
                time.sleep(.25)
                state = request(port, path, key)


def generate(job):
    recipe = lookup(job["recipe"])
    ident = recipe["id"]
    if not recipe["installed"]:
        raise Failure("Install the image model first.")
    if job["operation"] != "generate" and not recipe["edit"]:
        raise Failure("Choose a model with image editing support.")
    before = status(ident)
    if before["unit"] not in ("inactive", "failed", "active"):
        raise Failure("This model is changing state. Please try again shortly.")
    if before["unit"] != "active":
        check_runtime(before)
    if cancelled:
        return
    started = False
    # Never evict other models or stop a service that was already running.
    try:
        with subprocess.Popen([*CLI, "hold", ident], stdin=subprocess.PIPE, stdout=subprocess.DEVNULL,
                              stderr=subprocess.DEVNULL) as hold:
            if before["unit"] != "active":
                notify(progress="Starting the local model…")
                outcome = command("start", ident, timeout=180)
                started = b"already running" not in outcome
            current = status(ident)
            if current["unit"] != "active" or hold.poll() is not None:
                raise Failure("Could not reserve the local model. Try again shortly.")
            if not cancelled:
                render(current["port"], job)
    finally:
        if started:
            try:
                if not cancelled:
                    notify(progress="Releasing model memory…")
                command("stop", "--unless-used", ident, timeout=45)
            except Failure:
                notify(warning="Use the model manager to release the image model if needed.")


def stop(*_):
    global cancelled
    cancelled = True


def main():
    os.umask(0o077)
    if sys.argv[1:] == ["list"]:
        notify(models=catalog())
    elif len(sys.argv) == 3 and sys.argv[1] == "verify":
        recipe = lookup(sys.argv[2])
        if not recipe["installed"]:
            raise Failure("This image model is not installed.")
        # Disk integrity and current free VRAM are independent. Starting a
        # real job always repeats the stricter device and memory check.
        spec = status(recipe["id"], require_fit=False)
        check_runtime(spec)
        if not spec["fits"]:
            recipe["reason"] = fit_problem(spec)
        notify(models=[recipe])
    elif len(sys.argv) == 3 and sys.argv[1] == "install":
        recipe = next((m for m in catalog() if m["id"] == sys.argv[2]), None)
        if recipe is None:
            raise Failure("This image model is unavailable. Refresh the model list.")
        if not recipe["installed"] and not recipe.get("pending"):
            command("use", recipe["id"], "--detach", timeout=180)
        notify(models=catalog(), message="The model manager handles this download. You can keep editing.")
    elif sys.argv[1:] == ["generate"]:
        signal.signal(signal.SIGTERM, stop)
        generate(json.loads(Path("request.json").read_text(encoding="utf8")))
    else:
        raise Failure("Unknown image task.")


if __name__ == "__main__":
    try:
        main()
    except Failure as error:
        notify(error=str(error))
        sys.exit(1)
    except (OSError, ValueError, TypeError, KeyError, AttributeError, IndexError, http.client.HTTPException):
        notify(error="Could not read a local model response. Check the model manager and try again.")
        sys.exit(1)
