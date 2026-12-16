#!/usr/bin/env python3
"""OmaImage shared user font library. JSON protocol; no fontTools dependency.
All writes use private staging or no-follow directory descriptors under the
user font root. The UI confirms removal and previews imports before install.
"""
import contextlib
import ctypes as C
import ctypes.util
import fcntl
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import stat
import subprocess
import sys
import tempfile
import uuid
import zipfile

EXTENSIONS = {'.ttf', '.otf', '.ttc', '.otc'}
MAX_FILE, MAX_TOTAL, MAX_FONTS, MAX_ENTRIES = 64*1024*1024, 256*1024*1024, 512, 8192
NOFOLLOW = os.O_NOFOLLOW | os.O_CLOEXEC
DIR = os.O_RDONLY | os.O_DIRECTORY | NOFOLLOW

def roots():
    return Path.home() / '.local/share/fonts', Path.home() / '.local/share/omaimage/font-manager'

@contextlib.contextmanager
def directory(path, create=False):
    path = Path(path).absolute()
    fd = os.open('/', DIR)
    try:
        for part in path.parts[1:]:
            if part in ('', '.', '..'): raise ValueError('Invalid directory.')
            if create:
                try: os.mkdir(part, 0o755, dir_fd=fd)
                except FileExistsError: pass
            nxt = os.open(part, DIR, dir_fd=fd)
            os.close(fd)
            fd = nxt
        yield fd
    finally:
        os.close(fd)

def read_file(path):
    path = Path(path).absolute()
    with directory(path.parent) as parent:
        fd = os.open(path.name, os.O_RDONLY | NOFOLLOW | os.O_NONBLOCK, dir_fd=parent)
        with os.fdopen(fd, 'rb') as stream:
            st = os.fstat(stream.fileno())
            if not stat.S_ISREG(st.st_mode) or st.st_size > MAX_FILE:
                raise ValueError('A font must be a regular file smaller than 64 MB.')
            data = stream.read(MAX_FILE + 1)
    if len(data) > MAX_FILE: raise ValueError('Font file is too large.')
    return data

def digest(data): return hashlib.sha256(data).hexdigest()

def atomic_file(parent, name, data, replace=False):
    temp = '.oma-' + uuid.uuid4().hex
    fd = os.open(temp, os.O_WRONLY | os.O_CREAT | os.O_EXCL | NOFOLLOW, 0o644, dir_fd=parent)
    try:
        with os.fdopen(fd, 'wb') as stream:
            stream.write(data)
            stream.flush()
            os.fsync(stream.fileno())
        if replace:
            os.rename(temp, name, src_dir_fd=parent, dst_dir_fd=parent)
        else:
            os.link(temp, name, src_dir_fd=parent, dst_dir_fd=parent, follow_symlinks=False)
        os.fsync(parent)
    finally:
        try: os.unlink(temp, dir_fd=parent)
        except FileNotFoundError: pass

def json_write(path, obj):
    with directory(path.parent, True) as fd:
        atomic_file(fd, path.name, json.dumps(obj, ensure_ascii=False).encode(), True)

def scan(path):
    data = read_file(path)
    if data[:4] not in (b'\0\1\0\0', b'OTTO', b'ttcf', b'true', b'typ1'):
        raise ValueError('Not a supported OpenType or TrueType font: ' + Path(path).name)
    fc = C.CDLL(ctypes_name)
    fc.FcFreeTypeQuery.argtypes = [C.c_char_p, C.c_uint, C.c_void_p, C.POINTER(C.c_int)]
    fc.FcFreeTypeQuery.restype = C.c_void_p
    fc.FcPatternGetString.argtypes = [C.c_void_p, C.c_char_p, C.c_int, C.POINTER(C.c_char_p)]
    fc.FcPatternGetInteger.argtypes = [C.c_void_p, C.c_char_p, C.c_int, C.POINTER(C.c_int)]
    fc.FcPatternDestroy.argtypes = [C.c_void_p]
    faces, count = [], C.c_int(1)
    index = 0
    while index < count.value:
        pattern = fc.FcFreeTypeQuery(os.fsencode(path), index, None, C.byref(count))
        if not pattern or count.value > 128:
            if pattern: fc.FcPatternDestroy(pattern)
            raise ValueError('Unable to read this font or too many faces: ' + Path(path).name)
        try:
            face = {'index': index}
            for key in ('family', 'style', 'fullname', 'postscriptname'):
                value = C.c_char_p()
                face[key] = value.value.decode('utf-8', 'replace') if fc.FcPatternGetString(pattern, key.encode(), 0, C.byref(value)) == 0 and value.value else ''
            if not face['family']: raise ValueError('Font has no family name.')
            faces.append(face)
        finally: fc.FcPatternDestroy(pattern)
        index += 1
    return {'path': str(path), 'file': Path(path).name, 'sha256': digest(data), 'faces': faces, 'bytes': len(data)}

ctypes_name = C.util.find_library('fontconfig') or 'libfontconfig.so.1'

class Library:
    def __init__(self):
        self.fonts, self.state = roots()
        with directory(self.state, True): pass
        self.staging = self.state / 'staging'
        self.disabled = self.state / 'disabled'

    def stage_dir(self, token):
        if not re.fullmatch('[a-f0-9]{32}', token): raise ValueError('Invalid font preview.')
        return self.staging / token

    def stage(self, paths):
        if not paths or len(paths) > MAX_FONTS: raise ValueError('Choose up to 512 font files, folders or ZIP archives.')
        token = uuid.uuid4().hex
        folder = self.stage_dir(token)
        with directory(folder, True): pass
        entries, seen, total, visits = [], set(), 0, 0
        def add(name, data):
            nonlocal total
            if len(data) > MAX_FILE: raise ValueError('A font is larger than 64 MB.')
            total += len(data)
            if total > MAX_TOTAL: raise ValueError('Choose less than 256 MB of fonts at a time.')
            sha = digest(data)
            if sha in seen: return
            if len(entries) >= MAX_FONTS: raise ValueError('Choose up to 512 fonts at a time.')
            seen.add(sha)
            ext = Path(name).suffix.lower()
            dest = folder / (sha + ext)
            with directory(folder) as fd: atomic_file(fd, dest.name, data)
            item = scan(dest)
            item['source'] = str(name)
            entries.append(item)
        def visit(path):
            nonlocal visits
            visits += 1
            if visits > MAX_ENTRIES: raise ValueError('This folder contains too many files.')
            st = path.lstat()
            if stat.S_ISLNK(st.st_mode): raise ValueError('Choose original font files, without symbolic links.')
            if stat.S_ISDIR(st.st_mode):
                # Never descend into linked directories; read_file also checks every ancestor.
                with directory(path): pass
                for child in sorted(path.iterdir()): visit(child)
            elif path.suffix.lower() in EXTENSIONS:
                add(path, read_file(path))
            elif path.suffix.lower() == '.zip':
                import io
                archive = read_file(path)
                with zipfile.ZipFile(io.BytesIO(archive)) as z:
                    if len(z.infolist()) > MAX_ENTRIES: raise ValueError('This archive has too many entries.')
                    declared = 0
                    for item in z.infolist():
                        p = PurePosixPath(item.filename)
                        if p.is_absolute() or '..' in p.parts or '\\' in item.filename or stat.S_ISLNK(item.external_attr >> 16):
                            raise ValueError('The ZIP archive contains an unsafe path or symbolic link.')
                        if item.is_dir() or p.suffix.lower() not in EXTENSIONS: continue
                        declared += item.file_size
                        if item.flag_bits & 1 or item.file_size > MAX_FILE or declared > MAX_TOTAL:
                            raise ValueError('The font archive is encrypted or too large.')
                        with z.open(item) as stream: data = stream.read(MAX_FILE + 1)
                        add(item.filename, data)
        try:
            for path in paths: visit(Path(path).absolute())
            if not entries: raise ValueError('No OpenType or TrueType fonts were found.')
            result = {'token': token, 'entries': entries, 'owner': os.getppid()}
            json_write(folder / 'manifest.json', result)
            return result
        except Exception:
            shutil.rmtree(folder)
            raise

    def cancel(self, token):
        folder = self.stage_dir(token)
        if folder.exists():
            with directory(folder): pass
            shutil.rmtree(folder)
        return {}

    def install(self, token):
        folder = self.stage_dir(token)
        manifest = json.loads(read_file(folder / 'manifest.json'))
        installed, skipped = [], []
        # Validate every staged file before writing any active font.
        entries = []
        for item in manifest['entries']:
            name = Path(item['path']).name
            if str(folder / name) != item['path']: raise ValueError('Invalid staged font path.')
            data = read_file(folder / name)
            if digest(data) != item['sha256']: raise ValueError('A staged font changed. Preview the files again.')
            family = item['faces'][0]['family']
            safe = re.sub(r'[^\w .-]', '_', family, flags=re.UNICODE).strip(' .')[:80] or 'Font'
            target = self.fonts / safe / name
            entries.append((target, data))
        # OmaFont may already have installed identical bytes under its own filename.
        candidates = {}
        if self.fonts.exists():
            with directory(self.fonts): pass
            for base, dirs, files in os.walk(self.fonts, followlinks=False):
                dirs[:] = [d for d in dirs if not (Path(base) / d).is_symlink()]
                for name in files:
                    candidate = Path(base) / name
                    st = candidate.lstat()
                    if stat.S_ISREG(st.st_mode) and candidate.suffix.lower() in EXTENSIONS:
                        candidates.setdefault(st.st_size, []).append(candidate)
        created = []
        try:
            for target, data in entries:
                sha = digest(data)
                duplicate = None
                for candidate in candidates.get(len(data), []):
                    try:
                        if digest(read_file(candidate)) == sha:
                            duplicate = candidate
                            break
                    except OSError: continue
                if duplicate:
                    skipped.append(str(duplicate))
                    continue
                with directory(target.parent, True) as fd:
                    try: atomic_file(fd, target.name, data)
                    except FileExistsError:
                        if digest(read_file(target)) != sha: raise ValueError('An installed font conflicts with the preview.')
                        skipped.append(str(target))
                    else:
                        installed.append(str(target))
                        created.append(target)
                        candidates.setdefault(len(data), []).append(target)
        except Exception:
            # Roll back only files this request created; never overwrite existing fonts.
            for target in reversed(created):
                with directory(target.parent) as fd: os.unlink(target.name, dir_fd=fd)
            raise
        self.cancel(token)
        return {'installed': installed, 'skipped': skipped, 'warning': self.cache()}

    def user_path(self, path):
        path = Path(os.path.abspath(path))
        try: relative = path.relative_to(self.fonts)
        except ValueError: raise ValueError('Only fonts in your shared user library can be changed.')
        if not relative.parts or path.suffix.lower() not in EXTENSIONS: raise ValueError('Select a user font file.')
        return path, relative

    def disable(self, path):
        path, relative = self.user_path(path)
        data = read_file(path)
        item = scan(path)
        token = uuid.uuid4().hex
        dest = self.disabled / token
        item.update({'token': token, 'original': str(relative), 'path': str(dest / path.name)})
        with directory(dest, True) as fd: atomic_file(fd, path.name, data)
        json_write(dest / 'manifest.json', item)
        # Verify the selected file still contains the bytes we preserved.
        with directory(path.parent) as fd:
            if digest(read_file(path)) != item['sha256']: raise ValueError('The selected font changed. Refresh the list.')
            os.unlink(path.name, dir_fd=fd)
            os.fsync(fd)
        return {'warning': self.cache()}

    def disabled_entries(self):
        if not self.disabled.exists(): return []
        result = []
        with directory(self.disabled): pass
        for folder in sorted(self.disabled.iterdir()):
            if not re.fullmatch('[a-f0-9]{32}', folder.name): continue
            item = json.loads(read_file(folder / 'manifest.json'))
            if str(folder / Path(item['path']).name) != item['path']: raise ValueError('Invalid disabled font path.')
            result.append(item)
        return result

    def enable(self, token):
        if not re.fullmatch('[a-f0-9]{32}', token): raise ValueError('Invalid disabled font.')
        folder = self.disabled / token
        item = json.loads(read_file(folder / 'manifest.json'))
        target, _ = self.user_path(self.fonts / item['original'])
        source = folder / Path(item['path']).name
        data = read_file(source)
        if digest(data) != item['sha256']: raise ValueError('The disabled font has changed.')
        with directory(target.parent, True) as fd:
            try: atomic_file(fd, target.name, data)
            except FileExistsError:
                if digest(read_file(target)) != item['sha256']: raise ValueError('A different font already occupies this location.')
        shutil.rmtree(folder)
        return {'warning': self.cache()}

    def remove(self, path):
        path, _ = self.user_path(path)
        scan(path)
        with directory(path.parent) as fd:
            os.unlink(path.name, dir_fd=fd)
            os.fsync(fd)
        return {'warning': self.cache()}

    def cache(self):
        if not self.fonts.exists(): return ''
        try:
            result = subprocess.run(['fc-cache', '-f', str(self.fonts)], capture_output=True, text=True, timeout=120)
            if result.returncode: return 'Files were updated, but the system font cache could not refresh. Some apps may need to restart.'
        except (OSError, subprocess.TimeoutExpired):
            return 'Files were updated, but the system font cache could not refresh. Some apps may need to restart.'
        return ''

    def clean_abandoned_previews(self):
        if not self.staging.exists(): return
        with directory(self.staging): pass
        for folder in self.staging.iterdir():
            if not re.fullmatch('[a-f0-9]{32}', folder.name): continue
            with directory(folder): pass
            try:
                owner = int(json.loads(read_file(folder / 'manifest.json')).get('owner', 0))
            except (FileNotFoundError, ValueError): owner = 0
            alive = False
            if owner > 0:
                try: os.kill(owner, 0); alive = True
                except ProcessLookupError: pass
                except PermissionError: alive = True
            if not alive: shutil.rmtree(folder)

    def run(self, request):
        action = request.get('action')
        with directory(self.state) as fd:
            lock = os.open('.lock', os.O_RDWR | os.O_CREAT | NOFOLLOW, 0o600, dir_fd=fd)
            try:
                fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
                if action in ('stage', 'list'): self.clean_abandoned_previews()
                if action == 'stage': return self.stage(request['paths'])
                if action == 'install': return self.install(request['token'])
                if action == 'cancel': return self.cancel(request['token'])
                if action == 'disable': return self.disable(request['path'])
                if action == 'enable': return self.enable(request['token'])
                if action == 'remove': return self.remove(request['path'])
                if action == 'list': return {'entries': self.disabled_entries(), 'root': str(self.fonts)}
                raise ValueError('Unknown font operation.')
            finally: os.close(lock)

if __name__ == '__main__':
    try:
        request = json.loads(sys.stdin.read(1024*1024))
        print(json.dumps({'ok': True, **Library().run(request)}, ensure_ascii=False))
    except Exception as error:
        print(json.dumps({'ok': False, 'error': str(error)}, ensure_ascii=False))
        sys.exit(1)
