#!/usr/bin/env python3
"""Optional OmaImage v1 provider for a user-operated local WebUI API."""
import base64
import http.client
import json
import os
from pathlib import Path
import sys


def encode(file):
    return base64.b64encode(Path(file).read_bytes()).decode('ascii')


def run(request):
    task = request['operation']
    if request['version'] != 1 or task not in ('generate', 'edit'):
        raise ValueError('Unknown request')
    w, h = request['width'], request['height']
    if not (0 < w <= 4096 and 0 < h <= 4096 and w % 8 == 0 and h % 8 == 0):
        raise ValueError('Use canvas dimensions divisible by 8 up to 4096 per side')
    body = dict(width=w, height=h, prompt=request['prompt'], steps=20,
                batch_size=1, n_iter=1, save_images=False, send_images=True)
    mode = 'txt2img'
    if task == 'edit':
        mode = 'img2img'
        body.update(init_images=[encode(request['image'])], mask=encode(request['mask']),
                    mask_blur=0, inpainting_fill=1, denoising_strength=0.65)
    # No URL supplied by a document, HTTP proxy, redirect or remote host.
    conn = http.client.HTTPConnection('127.0.0.1', int(os.getenv('OMA_WEBUI_PORT', '7860')), timeout=540)
    try:
        conn.request('POST', '/sdapi/v1/' + mode, json.dumps(body), {'Content-Type': 'application/json'})
        reply = conn.getresponse()
        if reply.status != 200:
            raise ValueError('Local WebUI returned HTTP %d' % reply.status)
        limit = 128 * 1024 * 1024
        data = reply.read(limit + 1)
        if len(data) > limit:
            raise ValueError('Response too large')
        png = base64.b64decode(json.loads(data)['images'][0], validate=True)
        if not png.startswith(b'\x89PNG\r\n\x1a\n'):
            raise ValueError('Set the WebUI sample format to PNG')
        with Path(request['output']).open('xb') as output:
            output.write(png)
    finally:
        conn.close()


if __name__ == '__main__':
    try:
        run(json.loads(Path(sys.argv[1]).read_text(encoding='utf8')))
    except (OSError, ValueError, KeyError, IndexError, TypeError, http.client.HTTPException) as error:
        print(str(error)[:240], file=sys.stderr)
        sys.exit(1)
