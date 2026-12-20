# SPDX-License-Identifier: GPL-3.0-or-later
"""MBE <-> CSV for the host test, ported from RyoTune/MVLibraryNET (MBE/Mbe.cs, Sheet.cs)."""
import csv, struct, sys
T = {'intarray': 0, 'unk1': 1, 'int32': 2, 'int': 2, 'int16': 3, 'short': 3, 'int8': 4, 'byte': 4,
     'float': 5, 'string3': 6, 'string': 7, 'string2': 8, 'bool': 9, 'empty': 10}
PROPS = {0: (8, 16), 1: (0, 0), 2: (4, 4), 3: (2, 2), 4: (1, 1), 5: (4, 4), 6: (8, 8), 7: (8, 8), 8: (8, 8), 9: (4, 4), 10: (0, 0)}
al = lambda v, a: v if a == 0 else (v + a - 1) // a * a

def layout(types):
    ofs = bits = 0; out = []
    for t in types:
        a, s = PROPS[t]
        if t != 9 or bits >= 32:
            if bits: ofs += 4
            ofs = al(ofs, a); bits = 0
        out.append(ofs)
        if t == 9: bits += 1
        else: ofs += s
    return out

def write(path, sheets):
    """sheets: list of (name, rowsize|None, header, rows) from CSV."""
    b = bytearray(struct.pack('<II', 0x41505845, len(sheets))); chnk = []
    for name, header, rows in sheets:
        types = [T[h.split(' ')[0].lower()] for h in header]
        ofs = layout(types)
        last = max(i for i, t in enumerate(types) if t not in (1, 10)) if any(t not in (1, 10) for t in types) else 0
        rowsize = ofs[last] + PROPS[types[last]][1]
        b += bytes(al(len(b), 8) - len(b))
        nb = (name + '\0').encode(); nb += bytes(al(len(nb), 4) - len(nb))
        b += struct.pack('<I', len(nb)) + nb + struct.pack('<I', len(types)) + struct.pack('<%dI' % len(types), *types)
        b += struct.pack('<II', rowsize, len(rows))
        b += bytes(al(len(b), 8) - len(b))
        stride = al(rowsize, 8)
        for r in rows:
            pos = len(b); row = bytearray(b'\xcc' * stride); bits = None
            for c, t in enumerate(types):
                v = r[c] if c < len(r) else ''
                o = ofs[c]
                if t == 2: struct.pack_into('<i', row, o, int(v))
                elif t == 5: struct.pack_into('<f', row, o, float(v))
                elif t == 9: struct.pack_into('<I', row, o, (struct.unpack_from('<I', row, o)[0] if row[o:o+4] != b'\xcc'*4 else 0) | ((v == 'true') << 0))
                elif t in (6, 7, 8):
                    struct.pack_into('<q', row, o, 0)
                    if v: chnk.append((pos + o, v))
            b += row
    b += bytes(al(len(b), 8) - len(b))
    items = b''
    for o, s in chnk:
        e = s.replace('\r\n', '\n').encode(); n = al(len(e) + 2, 4); e += bytes(n - len(e))
        items += struct.pack('<II', o, n) + e
    b += struct.pack('<II', 0x4B4E4843, len(chnk)) + items
    open(path, 'wb').write(b)

def read(path):
    d = open(path, 'rb').read(); p = 8; n = struct.unpack_from('<I', d, 4)[0]; sheets = []; cells = {}
    for _ in range(n):
        p = al(p, 4); ln, = struct.unpack_from('<I', d, p); p += 4
        name = d[p:p+ln].split(b'\0')[0].decode(); p += ln
        nc, = struct.unpack_from('<I', d, p); p += 4
        types = list(struct.unpack_from('<%dI' % nc, d, p)); p += 4 * nc
        rs, nr = struct.unpack_from('<II', d, p); p += 8; p = al(p, 8)
        ofs = layout(types); rows = []
        for r in range(nr):
            row = []
            for c, t in enumerate(types):
                o = p + ofs[c]
                if t == 2: row.append(str(struct.unpack_from('<i', d, o)[0]))
                elif t in (6, 7, 8): row.append(('S', o))
                else: row.append('')
            rows.append(row); p += al(rs, 8)
        sheets.append((name, types, rows))
    p = al(p, 8); assert struct.unpack_from('<I', d, p)[0] == 0x4B4E4843
    cnt, = struct.unpack_from('<I', d, p + 4); p += 8
    for _ in range(cnt):
        o, ln = struct.unpack_from('<II', d, p); p += 8
        cells[o] = d[p:p+ln].split(b'\0')[0].decode(); p += ln
    assert p == len(d), (p, len(d))
    for name, types, rows in sheets:
        for row in rows:
            for i, v in enumerate(row):
                if isinstance(v, tuple): row[i] = cells.pop(v[1], '')
    assert not cells, 'CHNK offsets that point at no string cell: %r' % list(cells)[:5]
    return {name: rows for name, types, rows in sheets}

def load_csv(path):
    rows = list(csv.reader(open(path, encoding='utf-8')))
    return rows[0], rows[1:]
