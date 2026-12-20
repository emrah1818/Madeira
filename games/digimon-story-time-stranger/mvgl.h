// SPDX-License-Identifier: GPL-3.0-or-later
/* Reads one file out of a .mvgl archive (MDB1), in plain C without the C
 * library. Layout as in RyoTune's MVLibraryNET (MvglHelper.cs, x64 structs):
 *   header  u32 magic "MDB1", u32 tree count, u32 name count, u32 data count,
 *           u64 data start, u64 total size
 *   tree    16 bytes each: u32 compare bit, u32 data id (~0 = folder), u32 left, u32 right
 *   names   128 bytes each, same index as the tree: 4 bytes extension
 *           ("mbe "), 124 bytes name ("data\shop"), zero-padded
 *   data    24 bytes each: u64 offset (from data start), u64 full size, u64 packed size
 * The data is one LZ4 block. Needs mb_* from mbepatch.h. */

/* read n bytes at off from an open archive; 1 = ok */
typedef int (*mv_read_fn)(void *h, unsigned long long off, void *buf, unsigned n);
typedef void *(*mv_alloc_fn)(mb_size n);
typedef void (*mv_free_fn)(void *p);

/* one LZ4 block (no frame), exact output size; 1 = ok */
static int mv_lz4(const mb_u8 *s, mb_size sn, mb_u8 *d, mb_size dn)
{
    mb_size i = 0, o = 0;
    while (i < sn)
    {
        unsigned t = s[i++], b;
        mb_size l = t >> 4, m, off;
        if (l == 15) do { if (i >= sn) return 0; b = s[i++]; l += b; } while (b == 255);
        if (i + l > sn || o + l > dn) return 0;
        mb_cpy(d + o, s + i, l); i += l; o += l;
        if (i >= sn) break;                      /* the last sequence has no match */
        if (i + 2 > sn) return 0;
        off = s[i] | (mb_size)s[i + 1] << 8; i += 2;
        if (!off || off > o) return 0;
        m = t & 15;
        if (m == 15) do { if (i >= sn) return 0; b = s[i++]; m += b; } while (b == 255);
        m += 4;
        if (o + m > dn) return 0;
        for (; m; m--, o++) d[o] = d[o - off];
    }
    return o == dn;
}

static char mv_low(char c) { return (c >= 'A' && c <= 'Z') ? c + 32 : (c == '/' ? '\\' : c); }

/* does entry (ext[4] + name[124]) spell want ("data\shop.mbe", any case, / or \)? */
static int mv_name_is(const mb_u8 *e, const char *want)
{
    int i, j, el = e[3] == ' ' || e[3] == 0 ? 3 : 4;
    for (i = 0; i < 124 && e[4 + i]; i++)
        if (!want[i] || mv_low((char)e[4 + i]) != mv_low(want[i])) return 0;
    if (want[i++] != '.') return 0;
    for (j = 0; j < el; j++, i++)
        if (!want[i] || mv_low((char)e[j]) != mv_low(want[i])) return 0;
    return want[i] == 0;
}

/* Finds name in the archive and returns it unpacked (free with fr), its size in
 * *len. 0 if it is not there or anything does not fit. */
static mb_u8 *mv_extract(void *h, mv_read_fn rd, mv_alloc_fn al, mv_free_fn fr, const char *name, mb_size *len)
{
    mb_u8 hd[32], *tab = 0, *out = 0, *raw = 0;
    mb_u32 ntree, nname, ndata, i;
    mb_size start, tabsz, off, full, packed;
    if (!rd(h, 0, hd, 32) || mb_rd(hd) != 0x3142444D) return 0;      /* MDB1 */
    ntree = mb_rd(hd + 4); nname = mb_rd(hd + 8); ndata = mb_rd(hd + 12);
    start = mb_rd(hd + 16) | (mb_size)mb_rd(hd + 20) << 32;
    if (!ntree || ntree > 1000000 || nname > 1000000 || ndata > 1000000 || nname < ntree) return 0;
    tabsz = 16ull * ntree + 128ull * nname + 24ull * ndata;
    if (!(tab = al(tabsz)) || !rd(h, 32, tab, (unsigned)tabsz)) goto fail;
    for (i = 0; i < ntree; i++)
    {
        mb_u32 id = mb_rd(tab + 16ull * i + 4);
        const mb_u8 *d;
        if (id == 0xFFFFFFFF || id >= ndata || !mv_name_is(tab + 16ull * ntree + 128ull * i, name)) continue;
        d = tab + 16ull * ntree + 128ull * nname + 24ull * id;
        off = (mb_rd(d) | (mb_size)mb_rd(d + 4) << 32) + start;
        full = mb_rd(d + 8) | (mb_size)mb_rd(d + 12) << 32;
        packed = mb_rd(d + 16) | (mb_size)mb_rd(d + 20) << 32;
        if (!full || full > 64ull << 20 || !packed || packed > 64ull << 20) goto fail;
        if (!(out = al(full)) || !(raw = al(packed)) || !rd(h, off, raw, (unsigned)packed)) goto fail;
        if (!mv_lz4(raw, packed, out, full))
        {
            if (packed != full) goto fail;           /* stored as it is */
            mb_cpy(out, raw, full);
        }
        fr(raw); fr(tab);
        *len = full;
        return out;
    }
fail:
    if (raw) fr(raw);
    if (out) fr(out);
    if (tab) fr(tab);
    return 0;
}
