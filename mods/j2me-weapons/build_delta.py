"""Package CLDC-verified weapon changes as deltas against a supplied v481 JAR."""

import argparse
import difflib
import hashlib
from pathlib import Path
import re
import struct
import zipfile


def delta(source, target):
    packets = bytearray()
    if source:
        matches = difflib.SequenceMatcher(None, source, target, autojunk=False).get_matching_blocks()
    else:
        matches = [(0, len(target), 0)]
    written = 0
    for offset, start, length in matches:
        if length and length < 10:
            continue
        if start > written:
            packets += struct.pack('<BI', 1, start - written)
            packets += target[written:start]
        if length:
            packets += struct.pack('<BII', 0, length, offset)
        written = start + length
    return packets


def make_bundle(original, patched):
    changes = []
    if patched.is_dir():
        classes = {path.name: path.read_bytes() for path in patched.glob('*.class')}
    else:
        with zipfile.ZipFile(patched) as result:
            names = result.namelist()
            if len(set(names)) != len(names):
                raise ValueError('The patched JAR has duplicate entries.')
            classes = {name: result.read(name) for name in names if name.endswith('.class')}
    with zipfile.ZipFile(original) as base:
        available = set(base.namelist())
        if len(available) != len(base.namelist()):
            raise ValueError('The original JAR has duplicate entries.')
        for name, new in sorted(classes.items()):
            old = base.read(name) if name in available else b''
            if old == new:
                continue
            if not re.fullmatch(r'[A-Za-z0-9._$]+\.class', name):
                raise ValueError(f'Unsupported class name: {name}')
            if new[:6] != b'\xca\xfe\xba\xbe\x00\x03' or len(new) > 1024 * 1024:
                raise ValueError(f'Expected a verified Java ME class: {name}')
            encoded = name.encode('ascii')
            packets = delta(old, new)
            hashes = (hashlib.sha256(old).digest() if old else bytes(32)) + hashlib.sha256(new).digest()
            changes.append(bytes([len(encoded)]) + encoded +
                           struct.pack('<III', len(old), len(new), len(packets)) + hashes + packets)
    if not 1 <= len(changes) <= 255:
        raise ValueError('Expected at least one changed Java ME class.')
    return b'OWD1' + bytes([len(changes)]) + b''.join(changes)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('original', type=Path)
    parser.add_argument('patched', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    args.output.write_bytes(make_bundle(args.original, args.patched))


if __name__ == '__main__':
    main()
