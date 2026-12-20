# SPDX-License-Identifier: GPL-3.0-or-later
"""Writes a small .mvgl (MDB1) archive for the host test, layout as in
MVLibraryNET; every file is one LZ4 block (simple greedy compressor).
usage: python3 mvgl.py out.mvgl name=file ...   (name like data\\shop.mbe)"""
import struct, sys

def lz4(src):
    out, i, lit, n, table = bytearray(), 0, 0, len(src), {}
    def seq(lit_from, lit_to, off, mlen):
        l = lit_to - lit_from
        tok = (min(l, 15) << 4) | (min(mlen - 4, 15) if off else 0)
        out.append(tok)
        if l >= 15:
            r = l - 15
            while r >= 255: out.append(255); r -= 255
            out.append(r)
        out.extend(src[lit_from:lit_to])
        if off:
            out.extend(struct.pack('<H', off))
            if mlen - 4 >= 15:
                r = mlen - 4 - 15
                while r >= 255: out.append(255); r -= 255
                out.append(r)
    while i + 12 <= n:
        key = src[i:i + 4]; j = table.get(key); table[key] = i
        if j is not None and i - j < 65536:
            m = 4
            while i + m < n - 5 and src[j + m] == src[i + m]: m += 1
            seq(lit, i, i - j, m); i += m; lit = i
        else:
            i += 1
    seq(lit, n, 0, 0)
    return bytes(out)

def write(path, files):
    files = sorted(files)
    tree = [(0xFFFFFFFF, 0xFFFFFFFF)]          # a root/folder entry like the real ones
    names = [b'\0' * 128]
    data, blob = [], bytearray()
    for idx, (name, content) in enumerate(files):
        stem, ext = name.rsplit('.', 1)
        names.append(ext.encode().ljust(4, b' ')[:4] + stem.encode().ljust(124, b'\0'))
        packed = lz4(content)
        data.append((len(blob), len(content), len(packed))); blob += packed
        tree.append((0, idx))
    start = 32 + 16 * len(tree) + 128 * len(names) + 24 * len(data)
    hdr = struct.pack('<4sIIIQQ', b'MDB1', len(tree), len(names), len(data), start, start + len(blob))
    with open(path, 'wb') as f:
        f.write(hdr)
        for bit, did in tree: f.write(struct.pack('<IIII', bit, did, 0, 0))
        for nm in names: f.write(nm)
        for d in data: f.write(struct.pack('<QQQ', *d))
        f.write(blob)

if __name__ == '__main__':
    write(sys.argv[1], [(a.split('=', 1)[0], open(a.split('=', 1)[1], 'rb').read()) for a in sys.argv[2:]])
