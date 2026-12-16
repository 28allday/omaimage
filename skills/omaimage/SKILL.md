---
name: omaimage
description: Use OmaImage from the terminal to check or install local AI models, select subjects and objects, refine masks, remove objects with AI Fill, upscale photos, generate images, edit by prompt or extend a canvas. Use for saved photo and layered document workflows with OmaImage, including SAM 3, SAM 2.1, LaMa, Nomos8k, FLUX and Z-Image.
---

# OmaImage

Use the installed `omaimage` command. In a built source checkout use `bin/run`
in its place. Each job reads saved files and exits. It cannot see unsaved
editor changes or modify an open document's Undo history.

## Check what is available

Run `omaimage ai list --json` and match each model's `commands`, `installed`
and, where present, `fits` and `reason` to the request. Use
`omaimage ai COMMAND --help` for this build's options. Diagnose missing
files with `omaimage ai verify bundled --json` or verify a specific model
such as `omaimage ai verify sam3 --json`. Verification checks installation.
Run a small job to confirm the model works.

- Prefer local models. Use `--device auto` to override a CPU preference
  for one job or `--cpu` for a CPU image job. Local recipes require a GPU.
- Only install models the user requests. Run `omaimage ai install sam3`,
  `omaimage ai install flux` or `omaimage ai install z-image`. Recheck
  `list` until a queued download finishes or fails.
- SAM 3 requires the user's approval of the [model terms](https://huggingface.co/facebook/sam3)
  and access through huggingface.co. Use an existing login, approved files
  via `--from-dir` or a secret manager piped to `--token-stdin`. Keep tokens
  out of chat, command arguments and logs. A custom `--provider` executes
  a program that may transfer data. Use it only at the user's request.

## Choose files

Quote paths and choose fresh outputs in an existing writable directory.
Preserve originals. Use `--force` only for an explicitly requested replacement.
DNG and other RAW inputs use default development settings. Use PSD or PSB
to keep layers, PNG or JPEG for a flattened result, and PNG for masks.

## Select, refine and remove

```sh
omaimage ai select subject -i photo.jpg -o subject.png --json
omaimage ai select -i photo.jpg --text "red car" -o car.png --json
omaimage ai select -i photo.jpg --mask car.png --add-area --box 40,60,180,200 --exclude 55,65 -o both.png --json
omaimage ai refine -i photo.jpg --mask both.png --radius 6 --shift 1 -o edges.png --json
omaimage ai fill -i photo.jpg --mask edges.png --delete-margin 2 -o repaired.psd --json
omaimage ai remove -i photo.jpg --stroke "80,90;180,100" --diameter 20 -o spot.png --json
```

- Choose `subject`, `people`, `animal` or `sky` for automatic selection.
  Text requires SAM 3. For clicks and boxes, automatic selection can fall
  back to bundled SAM 2.1. Force it with `--model sam2` on `select` or
  `--selection-model sam2` on `fill` or `edit`.
- Use zero-based pixels from the top left. `--point X,Y` includes a pixel,
  `--exclude X,Y` excludes one. `--box X0,Y0,X1,Y1` guides SAM.
  `--rect X,Y,W,H` draws a literal rectangle. Adjust sample coordinates
  to the image. Use `--add-area` before a new prediction to keep earlier
  areas. Use `--paint` or `--erase` with a quoted stroke for manual fixes.
- Inspect the mask at source dimensions. White selects, black protects and
  gray partially selects. Refine edges before removal. For a single object
  use `omaimage ai fill -i photo.jpg --text "red car" -o clean.png --json`.
  LaMa fills directly and grows eligible object edges by 2 px.
  Saved masks are used as drawn. Add `--delete-margin 2` for an unexpanded,
  unfeathered object mask. Skip it if `select --removal-mask` already grew
  the mask. Leave surrounding image for the fill.

## Enlarge, generate, edit or extend

```sh
omaimage ai upscale -i photo.jpg --factor 2 --strength 70 -o large.psd --json
omaimage ai generate --model z-image --width 768 --height 640 --seed 42 --prompt "A cottage in a valley" -o cottage.png --json
omaimage ai edit -i cottage.png --model flux --rect 100,150,200,180 --prompt "Paint the door blue" -o painted.psd --json
omaimage ai extend -i cottage.png --right 128 --top 64 -o wider.png --json
omaimage ai extend -i cottage.png --left 192 --model flux --prompt "Continue the valley with a stream" -o panorama.psd --json
```

Nomos8k supports 2× and 4× with strength 0–100. Generate with FLUX or
Z-Image. Supply `-i` instead of dimensions for a new layer. FLUX can also
edit and extend. Limit edits with `--mask` or selection options, otherwise
the whole image is edited. Prompt-free extension uses bundled LaMa.
Use `--prompt-file -` to read UTF-8 text from standard input.

Check the exit status and the single JSON object's `ok` field. On failure
read `error`. On success check the output path, dimensions and visible
result, especially mask edges and seams. Report the saved file, model,
any fallback or warning, and the seed when returned.
