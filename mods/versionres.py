"""A Windows version resource (.res) for a plugin, written directly (no rc.exe / llvm-rc needed): both link.exe and
lld-link take the .res as an input file, so the MSVC and the clang (CI) builds get the same "Details" tab in Explorer -
product, publisher, description, version - instead of an anonymous DLL (antivirus heuristics score unknown DLLs worse).

The version comes from DS2_VERSION, else a release tag in GITHUB_REF_NAME (vX.Y.Z or vX.Y.Z-betaN, the CI tag build), else 0.0.0.
A beta is X.Y.Z.N with the prerelease flag set: mods/news/news_ui.cpp reads both, so a beta knows that X.Y.Z itself is newer.
"""
import os, re, struct

PRODUCT = 'DS2 Revival'
COMPANY = 'DS2Revival (contact@dsii.uk)'
COPYRIGHT = 'DS2Revival contributors - https://dsii.uk'
DESCRIPTIONS = {
    'DS2Multiplayer': 'DS2 Revival: online and LAN multiplayer for Dungeon Siege II',
    'DS2Widescreen': 'DS2 Revival: widescreen, interface scale, display modes, photo mode',
    'DS2Graphics': 'DS2 Revival: anti-aliasing, sharpening, filtering, SSAO',
    'DS2Fixes': 'DS2 Revival: game bug fixes',
    'DS2BrokenWorld': 'DS2 Revival: Broken World on Steam, frame-rate fix',
    'DS2ModLoader': 'DS2 Revival: drop-in mods loader',
    'DS2Online': 'DS2 Revival: the MMO (Multiplayer > MMO)',
}


def version():
    """(four numbers, the version as text, whether it is a beta)."""
    v = os.environ.get('DS2_VERSION', '')
    if not v:
        ref = os.environ.get('GITHUB_REF_NAME', '')
        v = ref if re.fullmatch(r'v?\d+(\.\d+){1,3}|v?\d+\.\d+\.\d+-beta[1-9]\d*', ref) else '0.0.0'
    text = v.lstrip('v')
    numbers, _, beta = text.partition('-beta')
    nums = [int(x) for x in numbers.split('.')][:4]
    nums += [0] * (4 - len(nums))
    if beta:
        nums[3] = int(beta)
    return nums, text, bool(beta)


def _block(key, value=b'', wtype=1, value_len=None, children=b''):
    """One VS_VERSIONINFO-style node: wLength, wValueLength, wType, szKey (UTF-16, 0-terminated), padding, value, padding, children."""
    head_key = key.encode('utf-16-le') + b'\0\0'
    body = struct.pack('<HHH', 0, 0, 0) + head_key
    body += b'\0' * (-len(body) % 4)
    body += value
    body += b'\0' * (-len(body) % 4)
    body += children
    vlen = value_len if value_len is not None else len(value)
    return struct.pack('<HHH', len(body), vlen, wtype) + body[6:]


def _string(key, text):
    data = text.encode('utf-16-le') + b'\0\0'
    blk = _block(key, data, 1, len(data) // 2)
    return blk + b'\0' * (-len(blk) % 4)


def res_bytes(name):
    nums, text, beta = version()
    ms = (nums[0] << 16) | nums[1]
    ls = (nums[2] << 16) | nums[3]
    fixed = struct.pack('<13I', 0xFEEF04BD, 0x00010000, ms, ls, ms, ls, 0x3F, 2 if beta else 0, 0x00040004, 2, 0, 0, 0)   # VS_FF_PRERELEASE, VOS_NT_WINDOWS32, VFT_DLL
    strings = b''.join(_string(k, v) for k, v in (
        ('CompanyName', COMPANY), ('FileDescription', DESCRIPTIONS.get(name, PRODUCT + ': ' + name)), ('FileVersion', text),
        ('InternalName', name), ('LegalCopyright', COPYRIGHT), ('OriginalFilename', name + '.asi'), ('ProductName', PRODUCT),
        ('ProductVersion', text)))
    table = _block('040904b0', b'', 1, 0, strings)
    sfi = _block('StringFileInfo', b'', 1, 0, table + b'\0' * (-len(table) % 4))
    var = _block('Translation', struct.pack('<HH', 0x0409, 0x04B0), 0, 4)
    vfi = _block('VarFileInfo', b'', 1, 0, var)
    sfi += b'\0' * (-len(sfi) % 4)
    root = _block('VS_VERSION_INFO', fixed, 0, len(fixed), sfi + vfi)
    # .res: an empty first entry, then RT_VERSION (16) #1, language 0x0409
    empty = struct.pack('<IIHHHHIHHII', 0, 32, 0xFFFF, 0, 0xFFFF, 0, 0, 0, 0, 0, 0)
    header = struct.pack('<IIHHHHIHHII', len(root), 32, 0xFFFF, 16, 0xFFFF, 1, 0, 0x30, 0x0409, 0, 0)
    return empty + header + root + b'\0' * (-len(root) % 4)


def write(name, folder):
    path = os.path.join(folder, name + '.res')
    with open(path, 'wb') as f:
        f.write(res_bytes(name))
    return path
