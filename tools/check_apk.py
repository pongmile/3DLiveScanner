"""Validate the installable scanner APK, including each native dependency."""
import hashlib
import struct
import sys
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PAGE = 16384
ABI = 'lib/arm64-v8a/'
TANGO = 'libtango_3d_reconstruction.so'


def verify_elf(name, data):
    if data[:6] != b'\x7fELF\x02\x01' or struct.unpack_from('<H', data, 18)[0] != 183:
        raise ValueError(f'{name} is not little-endian ELF64 for AArch64')
    offset, = struct.unpack_from('<Q', data, 32)
    size, count = struct.unpack_from('<HH', data, 54)
    loads = 0
    for i in range(count):
        kind, _, file_off, address, _, _, _, align = struct.unpack_from('<II6Q', data, offset + i * size)
        if kind != 1:
            continue
        loads += 1
        if align < PAGE or align & (align - 1) or (address - file_off) % PAGE:
            raise ValueError(f'{name} has an incompatible LOAD segment {i}')
    if not loads:
        raise ValueError(f'{name} has no loadable segments')


def check(path):
    with zipfile.ZipFile(path) as apk:
        names = apk.namelist()
        if len(names) != len(set(names)) or apk.testzip():
            raise ValueError('Invalid ZIP directory or checksum')
        libs = [n for n in names if n.endswith('.so')]
        required = {ABI + lib for lib in ('lib3dscanner.so', 'libarcore_sdk_c.so',
                    'libarcore_sdk_jni.so', 'libhuawei_arengine_ndk.so', 'libc++_shared.so', TANGO)}
        missing = (required | {'AndroidManifest.xml', 'classes.dex'}) - set(names)
        if missing:
            raise ValueError(f'Missing files: {missing}')
        for name in libs:
            if not name.startswith(ABI):
                raise ValueError(f'Unexpected ABI: {name}')
            verify_elf(name, apk.read(name))
        original = ROOT / 'third_party/tango_3d_reconstruction/lib/arm64-v8a' / TANGO
        if apk.read(ABI + TANGO) != original.read_bytes():
            raise ValueError('The original Tango runtime must be packaged unchanged')
        print(f'{len(libs)} arm64 libraries passed 16 KB ELF checks')
        print('SHA-256', hashlib.sha256(path.read_bytes()).hexdigest())


if __name__ == '__main__':
    if len(sys.argv) != 2:
        sys.exit('Usage: python3 tools/check_apk.py path/to/app.apk')
    check(Path(sys.argv[1]))
