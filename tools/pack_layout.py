"""Shared source layout for the exporter, test copies and both DS2 packages."""
import hashlib
from pathlib import Path
import re

# Installation names are stable. A source folder can move without breaking
# player load orders, existing settings or the loader's Bestiary switches.
MOD_PACKS = {'BestiaryFix': 'bestiary', 'QuestFixes': 'questfixes'}
PACK_FILES = ('datapatch.txt', 'modinfo.ini')
HD_MODS = {'both': 'DS2Revival-HD', 'ds2': 'DS2Revival-HD-DS2', 'bw': 'DS2Revival-HD-BW'}
ART_TYPES = {'.dds', '.raw', '.asp', '.prs', '.glb', '.gltf', '.bin', '.png', '.jpg', '.jpeg', '.tga', '.bmp'}
ARCHIVES = ('DS2Revival.zip', 'DS2Revival-HD.zip')
RESERVED = re.compile(r'^(?:con|prn|aux|nul|com[1-9]|lpt[1-9])(?:\.|$)', re.I)


def hd_files(root):
    """Only explicitly listed files may leave the source tree or enter the pack."""
    folder = Path(root) / 'mods' / 'hd'
    seen = set()
    entries = []
    for line in (folder / 'files.txt').read_text(encoding='utf-8-sig').splitlines():
        name = line.strip()
        if not name or name.startswith('#'):
            continue
        parts = name.split('/')
        if (len(parts) < 3 or parts[0] not in HD_MODS or parts[1] != 'art'
                or any(not p or p.startswith('.') or p.endswith((' ', '.')) or RESERVED.match(p)
                       or any(c in '<>:"\\|?*' or ord(c) < 32 for c in p) for p in parts)
                or Path(name).suffix.lower() not in ART_TYPES or name.casefold() in seen):
            raise ValueError('invalid or duplicate HD overlay path: ' + name)
        seen.add(name.casefold())
        path = folder
        for part in parts:
            path = path / part
            if path.is_symlink():
                raise ValueError('linked HD overlay path: ' + name)
        if not path.resolve().is_relative_to(folder.resolve()) or not path.is_file() or not path.stat().st_size:
            raise ValueError('missing, empty or external HD overlay: ' + name)
        with path.open('rb') as f:
            if f.read(42).startswith(b'version https://git-lfs.github.com/spec/'):
                raise ValueError('unresolved Git LFS pointer: ' + name)
        entries.append(name)
    return sorted(entries)


def sha256(path):
    h = hashlib.sha256()
    with open(path, 'rb') as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b''):
            h.update(block)
    return h.hexdigest()


def checksum_line(path):
    return '%s  %s\n' % (sha256(path), Path(path).name)


def verify_checksums(dist):
    for name in ARCHIVES:
        archive = Path(dist) / name
        if (Path(dist) / (name + '.sha256')).read_text(encoding='ascii') != checksum_line(archive):
            raise ValueError('incorrect SHA-256 or filename for ' + name)
