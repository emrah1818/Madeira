// SPDX-License-Identifier: GPL-3.0-or-later
/* In-memory MBE (EXPA/CHNK) table patcher for Digimon Story Time Stranger.
 * Plain C without the C library, so the same code runs in dinput8.dll and in
 * the host test (tests/mbepatch-test.c).
 *
 * MBE layout (see RyoTune/MVLibraryNET, MBE/Mbe.cs and Sheet.cs):
 *   "EXPA" u32 sheet_count
 *   per sheet (start aligned to 4): u32 name_len, name[name_len],
 *     u32 entry_count, u32 entry_type[entry_count], u32 row_size, u32 row_count,
 *     align 8, row_count rows of ceil8(row_size) bytes
 *   align 8, "CHNK" u32 item_count, items: u32 file_offset_of_cell, then
 *     u32 len + len bytes (string) or u32 n + n*u32 (int array)
 * A string cell holds 0 in the row; its text is the CHNK item at its offset.
 * An empty string has no CHNK item.
 *
 * What it does:
 *   shop.mbe / shop_lineup:   rows of lineup group 1000 (Zudomon, shop 150) lose
 *                             their story flag (column 8); Zudomon and Wendimon
 *                             (group 1001) get 16 rows each for the recipes below;
 *   develop.mbe / develop_item: 16 recipes 9901-9916 that make items 901-916
 *                             (Digi-Eggs, Spirits, Omni Blade) for 10000 bits
 *                             each, without materials.
 *   shop.mbe / shop_lineup:   the In-Between Theater (shops 91-96) sells every item
 *                             for 1/100 of its price, without story flags.
 * Rows whose ID is already there are not added again. If a table does not look
 * as expected, the file is left as it is. */

typedef unsigned char mb_u8;
typedef unsigned int mb_u32;
typedef unsigned long long mb_size;

enum { MB_INTARR = 0, MB_UNK1 = 1, MB_INT = 2, MB_SHORT = 3, MB_BYTE = 4, MB_FLOAT = 5,
       MB_STR3 = 6, MB_STR = 7, MB_STR2 = 8, MB_BOOL = 9, MB_EMPTY = 10 };

#define MB_MAXSHEETS 16
#define MB_MAXCOLS 128
#define MB_MAXADD 1536
#define MB_MAXROWS 8192

struct mb_sheet {
    const char *name; mb_u32 name_len;
    const mb_u32 *types; mb_u32 ncols;
    mb_size rowcount_pos;          /* offset of the u32 row count */
    mb_size rows_pos;              /* offset of the first row */
    mb_u32 row_size, stride, nrows;
    mb_u32 col_ofs[MB_MAXCOLS];    /* byte offset of each column inside a row */
};

struct mb_file {
    const mb_u8 *d; mb_size len;
    mb_u32 nsheets;
    struct mb_sheet s[MB_MAXSHEETS];
    mb_size chnk_pos;              /* offset of "CHNK" */
    mb_u32 nitems;
};

static mb_u32 mb_rd(const mb_u8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (mb_u32)p[3] << 24; }
static void mb_wr(mb_u8 *p, mb_u32 v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
static mb_size mb_al(mb_size v, mb_size a) { return (v + a - 1) / a * a; }
static void mb_cpy(mb_u8 *d, const mb_u8 *s, mb_size n) { while (n--) *d++ = *s++; }
static void mb_zero(mb_u8 *d, mb_size n) { while (n--) *d++ = 0; }
static int mb_streq(const char *a, mb_u32 alen, const char *b)
{
    mb_u32 i;
    for (i = 0; i < alen && a[i]; i++) if (a[i] != b[i]) return 0;
    return b[i] == 0;
}

static int mb_type_size(mb_u32 t, mb_u32 *align)
{
    switch (t)
    {
    case MB_INTARR: *align = 8; return 16;
    case MB_INT: case MB_FLOAT: case MB_BOOL: *align = 4; return 4;
    case MB_SHORT: *align = 2; return 2;
    case MB_BYTE: *align = 1; return 1;
    case MB_STR3: case MB_STR: case MB_STR2: *align = 8; return 8;
    case MB_EMPTY: case MB_UNK1: *align = 0; return 0;
    }
    return -1;
}

/* column offsets, the same walk as Sheet(BinaryReader) */
static int mb_layout(struct mb_sheet *sh)
{
    mb_u32 ofs = 0, bits = 0, i;
    for (i = 0; i < sh->ncols; i++)
    {
        mb_u32 t = sh->types[i], al; int sz = mb_type_size(t, &al);
        if (sz < 0) return 0;
        if (t != MB_BOOL || bits >= 32)
        {
            if (bits > 0) ofs += 4;
            if (al) ofs = (mb_u32)mb_al(ofs, al);
            bits = 0;
        }
        sh->col_ofs[i] = ofs;
        if (t == MB_BOOL) bits++; else ofs += sz;
    }
    return 1;
}

static int mb_parse(struct mb_file *f, const mb_u8 *d, mb_size len)
{
    mb_size p = 8; mb_u32 i;
    f->d = d; f->len = len;
    if (len < 8 || mb_rd(d) != 0x41505845) return 0;   /* EXPA */
    f->nsheets = mb_rd(d + 4);
    if (f->nsheets > MB_MAXSHEETS) return 0;
    for (i = 0; i < f->nsheets; i++)
    {
        struct mb_sheet *sh = &f->s[i];
        p = mb_al(p, 4);
        if (p + 4 > len) return 0;
        sh->name_len = mb_rd(d + p); p += 4;
        if (p + sh->name_len + 4 > len) return 0;
        sh->name = (const char *)d + p; p += sh->name_len;
        sh->ncols = mb_rd(d + p); p += 4;
        if (sh->ncols > MB_MAXCOLS || p + 4ull * sh->ncols + 8 > len) return 0;
        sh->types = (const mb_u32 *)(d + p); p += 4ull * sh->ncols;
        sh->row_size = mb_rd(d + p); p += 4;
        sh->rowcount_pos = p;
        sh->nrows = mb_rd(d + p); p += 4;
        p = mb_al(p, 8);
        sh->rows_pos = p;
        sh->stride = (mb_u32)mb_al(sh->row_size, 8);
        p += (mb_size)sh->stride * sh->nrows;
        if (p > len || !mb_layout(sh)) return 0;
    }
    p = mb_al(p, 8);
    if (p + 8 > len || mb_rd(d + p) != 0x4B4E4843) return 0;  /* CHNK */
    f->chnk_pos = p;
    f->nitems = mb_rd(d + p + 4);
    return 1;
}

static struct mb_sheet *mb_find(struct mb_file *f, const char *name)
{
    mb_u32 i;
    for (i = 0; i < f->nsheets; i++) if (mb_streq(f->s[i].name, f->s[i].name_len, name)) return &f->s[i];
    return 0;
}

/* type of the cell at a file offset: 1 string, 2 int array, 0 unknown */
static int mb_cell_kind(const struct mb_file *f, mb_size ofs)
{
    mb_u32 i, c;
    for (i = 0; i < f->nsheets; i++)
    {
        const struct mb_sheet *sh = &f->s[i];
        mb_size r;
        if (ofs < sh->rows_pos || ofs >= sh->rows_pos + (mb_size)sh->stride * sh->nrows) continue;
        r = (ofs - sh->rows_pos) % sh->stride;
        for (c = 0; c < sh->ncols; c++)
        {
            if (sh->col_ofs[c] != r) continue;
            if (sh->types[c] == MB_STR || sh->types[c] == MB_STR2 || sh->types[c] == MB_STR3) return 1;
            if (sh->types[c] == MB_INTARR) return 2;
        }
    }
    return 0;
}

static int mb_int(const struct mb_file *f, const struct mb_sheet *sh, mb_u32 row, mb_u32 col)
{
    return (int)mb_rd(f->d + sh->rows_pos + (mb_size)row * sh->stride + sh->col_ofs[col]);
}

struct th_items;
/* one patch job: rows to add to one sheet, and string cells to clear */
struct mb_job {
    struct mb_sheet *sheet;
    mb_u32 nadd;
    int add[MB_MAXADD][32];        /* int columns only */
    mb_u32 addcols;                /* how many leading columns add[][] fills */
    int (*clear)(const struct mb_file *, const struct mb_sheet *, mb_u32 row, mb_u32 col);
    const struct th_items *items;  /* prices for the theater rows that are already there, or 0 */
    struct mb_sheet *params;       /* shop_parameter: theater shops -> group TH_LAST, or 0 */
    unsigned short plan[MB_MAXROWS];   /* per old row: 1 + index in items, 0 = leave it */
    mb_u32 cleared;
};
static void th_edit(const struct mb_file *f, const struct mb_job *job, mb_u32 row, mb_u8 *out);
static void th_params(const struct mb_file *f, const struct mb_sheet *ps, mb_u8 *out);

/* Builds the patched file into out (size returned via outlen). out may be 0 to
 * get the size only. Returns 1 on success. */
static int mb_rebuild(const struct mb_file *f, struct mb_job *job, mb_u8 *out, mb_size *outlen)
{
    const struct mb_sheet *sh = job->sheet;
    mb_size ins = sh->rows_pos + (mb_size)sh->stride * sh->nrows;   /* new rows go here */
    mb_size delta = (mb_size)sh->stride * job->nadd;
    mb_size p, o, q; mb_u32 i, nkept = 0;
    /* everything up to the insertion point */
    if (out)
    {
        mb_cpy(out, f->d, ins);
        mb_wr(out + sh->rowcount_pos, sh->nrows + job->nadd);
        if (job->items)
            for (i = 0; i < sh->nrows; i++) th_edit(f, job, i, out + sh->rows_pos + (mb_size)i * sh->stride);
        for (i = 0; i < job->nadd; i++)
        {
            mb_u8 *row = out + ins + (mb_size)i * sh->stride; mb_u32 c;
            mb_zero(row, sh->stride);
            for (c = 0; c < job->addcols; c++)
            {
                mb_u32 t = sh->types[c];
                if (t == MB_INT) mb_wr(row + sh->col_ofs[c], (mb_u32)job->add[i][c]);
            }
        }
        mb_cpy(out + ins + delta, f->d + ins, f->chnk_pos + 8 - ins);
        if (job->params) th_params(f, job->params, out + (job->params->rows_pos >= ins ? delta : 0));
    }
    /* CHNK items: shift offsets behind the insertion point, drop cleared cells */
    p = f->chnk_pos + 8; o = f->chnk_pos + delta + 8;
    job->cleared = 0;
    for (i = 0; i < f->nitems; i++)
    {
        mb_u32 cell, n; int kind; mb_size sz;
        if (p + 8 > f->len) return 0;
        cell = mb_rd(f->d + p);
        kind = mb_cell_kind(f, cell);
        n = mb_rd(f->d + p + 4);
        if (kind == 1) sz = 8 + (mb_size)n;
        else if (kind == 2) sz = 8 + 4ull * n;
        else return 0;                       /* unknown cell: leave the file alone */
        if (p + sz > f->len) return 0;
        if (kind == 1 && job->clear && cell >= sh->rows_pos && cell < ins)
        {
            mb_u32 row = (mb_u32)((cell - sh->rows_pos) / sh->stride), c;
            mb_size r = (cell - sh->rows_pos) % sh->stride;
            for (c = 0; c < sh->ncols && sh->col_ofs[c] != r; c++) ;
            if (c < sh->ncols && job->clear(f, sh, row, c)) { job->cleared++; p += sz; continue; }
        }
        if (out)
        {
            mb_cpy(out + o, f->d + p, sz);
            mb_wr(out + o, cell >= ins ? (mb_u32)(cell + delta) : cell);
        }
        o += sz; p += sz; nkept++;
    }
    q = f->len - p;                          /* trailing bytes, if any */
    if (out)
    {
        mb_wr(out + f->chnk_pos + delta + 4, nkept);
        mb_cpy(out + o, f->d + p, q);
    }
    *outlen = o + q;
    return 1;
}

/* ---- the Zudomon Digi-Egg shop ----
 * Like Nexus mod 92 "Early Digimentals" (SlimeDoll), option AddCraft: rows in
 * the crafting lineups of Zudomon (group 1000, shop 150) and Wendimon (group
 * 1001, shop 151) that point at develop_item recipes, column 5 (purchase limit)
 * = -1, no limit (Vulcanusmon and mod 92 have 1: buy once). Here the recipes are our own 9901-9916 (no
 * materials, 10000 bits); if develop.mbe could not be patched, the rows point
 * at the game's recipes 103-117 instead (same materials as at Vulcanusmon), so
 * a row never names a recipe that is not there. */
#define ZD_GROUP 1000          /* Zudomon: also loses its story locks */
#define ZD_ITEMS 16            /* 901-911 Digi-Eggs, 912-915 Spirits, 916 Omni Blade */
#define ZD_RECIPE0 9901

static const int zd_groups[2] = { 1000, 1001 };
/* the game's recipe for items 901..916 (911, Digi-Egg of Kindness, has none) */
static const int zd_vanilla[ZD_ITEMS] = { 103, 104, 105, 106, 107, 108, 109, 110, 111, 112, 0, 113, 114, 115, 116, 117 };

/* ---- the In-Between Theater shop ----
 * t30npc.lua opens shop 96 after the first clear and 91..95 before it, by story
 * progress; shop number = lineup group. All six get group 96 with every item, story flags go. Lineup column 6 is the price instead of the item's
 * own (-1 = the item's; shops 141 and 160-164 use it): set to 1/TH_DIV of the normal price in every row. */
#define TH_FIRST 91
#define TH_LAST 96
#define TH_DIV 100
#define TH_MAXITEMS 1984
struct th_items { mb_u32 n; int id[TH_MAXITEMS]; int price[TH_MAXITEMS]; };   /* price: lineup column 6 */

#include "item_ids.h"

static int th_is(int group) { return group >= TH_FIRST && group <= TH_LAST; }
/* story and side quest items (keys, parts, IDs); 732/733 are ordinary shop goods */
static int th_quest(int id) { return id >= 721 && id <= 800 && id != 732 && id != 733; }
static int th_card(int id) { return id >= 10001 && id <= 10999; }

/* theater price: the normal price without its last two zeros, rounded, at least 1 bit.
 * own: the item's price in item.mbe; if that is not above 0, the one in item_ids.h */
static int th_price(int id, int own)
{
    mb_u32 i;
    for (i = 0; own <= 0 && i < sizeof(th_known) / sizeof(th_known[0]); i++) if (th_known[i][0] == id) own = th_known[i][1];
    if (own <= 0) own = 500;
    own = own / TH_DIV + (own % TH_DIV >= TH_DIV / 2);
    return own > 0 ? own : 1;
}

static void th_add(struct th_items *t, int id, int own, int noquest, int nocards)
{
    if (id <= 0 || id >= 100000 || t->n >= TH_MAXITEMS) return;
    if (id == 805 || id == 806 || (id >= 824 && id <= 827)) return;   /* DLC costumes (dlc_info.mbe), not sold here */
    if ((noquest && th_quest(id)) || (nocards && th_card(id))) return;
    t->price[t->n] = th_price(id, own);
    t->id[t->n++] = id;
}

/* item IDs from a parsed item.mbe, or from item_ids.h if f is 0; 1 = ok */
static int th_collect(struct mb_file *f, struct th_items *t, int noquest, int nocards)
{
    mb_u32 i;
    t->n = 0;
    if (f)
    {
        struct mb_sheet *sh = mb_find(f, "item_parameter");
        if (!sh || sh->ncols < 10 || sh->types[0] != MB_INT || sh->types[9] != MB_INT) return 0;
        for (i = 0; i < sh->nrows; i++) th_add(t, mb_int(f, sh, i, 0), mb_int(f, sh, i, 9), noquest, nocards);
    }
    else
        for (i = 0; i < sizeof(th_known) / sizeof(th_known[0]); i++)
            th_add(t, th_known[i][0], th_known[i][1], noquest, nocards);
    return t->n > 0;
}

static void th_params(const struct mb_file *f, const struct mb_sheet *ps, mb_u8 *out)
{
    mb_u32 r;
    for (r = 0; r < ps->nrows; r++)
        if (th_is(mb_int(f, ps, r, 0))) mb_wr(out + ps->rows_pos + (mb_size)r * ps->stride + ps->col_ofs[2], TH_LAST);
}

/* rows of the table as it goes out: group, item and price of the theater rows */
static void th_edit(const struct mb_file *f, const struct mb_job *job, mb_u32 row, mb_u8 *out)
{
    const struct mb_sheet *sh = job->sheet; int k = job->plan[row];
    if (!k) return;
    mb_wr(out + sh->col_ofs[1], TH_LAST);
    mb_wr(out + sh->col_ofs[3], job->items->id[k - 1]);
    mb_wr(out + sh->col_ofs[5], (mb_u32)-1);
    mb_wr(out + sh->col_ofs[6], job->items->price[k - 1]);
    mb_wr(out + sh->col_ofs[7], (mb_u32)-1);
}

static int zd_has_id(const struct mb_file *f, const struct mb_sheet *sh, int id)
{
    mb_u32 r;
    for (r = 0; r < sh->nrows; r++) if (mb_int(f, sh, r, 0) == id) return 1;
    return 0;
}

/* All six theater shops get lineup group 96. Its missing items go into the rows
 * of groups 91-95, which are free then (they keep their IDs), so the table grows
 * only by what does not fit there: thousands of extra rows are suspected of
 * crashing the game when it saves. */
static int th_plan(struct mb_file *f, struct mb_sheet *sh, const struct th_items *t, struct mb_job *job)
{
    struct mb_sheet *ps = mb_find(f, "shop_parameter");
    mb_u32 r, i, found = 0, donor = 0;
    if (!ps || ps->ncols < 3 || ps->types[0] != MB_INT || ps->types[2] != MB_INT || sh->nrows > MB_MAXROWS) return 0;
    for (r = 0; r < ps->nrows; r++) if (th_is(mb_int(f, ps, r, 0)) && (mb_int(f, ps, r, 2) == mb_int(f, ps, r, 0) || mb_int(f, ps, r, 2) == TH_LAST)) found++;
    if (found != TH_LAST - TH_FIRST + 1) return 0;
    for (r = 0; r < sh->nrows; r++) job->plan[r] = 0;
    for (i = 0; i < t->n; i++)
    {
        for (r = 0; r < sh->nrows; r++)
            if (mb_int(f, sh, r, 1) == TH_LAST && mb_int(f, sh, r, 3) == t->id[i]) { job->plan[r] = i + 1; break; }
        if (r < sh->nrows) continue;
        while (donor < sh->nrows && !(th_is(mb_int(f, sh, donor, 1)) && mb_int(f, sh, donor, 1) != TH_LAST)) donor++;
        if (donor < sh->nrows) { job->plan[donor++] = i + 1; continue; }
        {
            int *a = job->add[job->nadd], id = TH_LAST * 100000 + t->id[i];     /* the game's own ID scheme */
            if (job->nadd >= MB_MAXADD) return 0;
            if (zd_has_id(f, sh, id)) continue;
            a[0] = id; a[1] = TH_LAST; a[2] = 0; a[3] = t->id[i];
            a[4] = 0; a[5] = -1; a[6] = t->price[i]; a[7] = -1;
            job->nadd++;
        }
    }
    job->params = ps; job->items = t;
    return 1;
}

static int zd_clear(const struct mb_file *f, const struct mb_sheet *sh, mb_u32 row, mb_u32 col)
{
    int g = mb_int(f, sh, row, 1);
    return col == 8 && (g == ZD_GROUP || th_is(g));
}

/* is there already a lineup row of this group for this recipe? */
static int zd_has_lineup(const struct mb_file *f, const struct mb_sheet *sh, int group, int recipe)
{
    mb_u32 r;
    for (r = 0; r < sh->nrows; r++) if (mb_int(f, sh, r, 1) == group && mb_int(f, sh, r, 3) == recipe) return 1;
    return 0;
}

static const mb_u32 zd_lineup_types[10] = { MB_INT, MB_INT, MB_EMPTY, MB_INT, MB_EMPTY, MB_INT, MB_INT, MB_INT, MB_STR2, MB_EMPTY };

/* which: 1 = shop.mbe, 2 = develop.mbe. own_recipes (shop only): 1 if
 * develop.mbe got recipes 9901-9916. Returns 1 if job is ready. */
static int zd_prepare(struct mb_file *f, int which, int own_recipes, const struct th_items *items, struct mb_job *job)
{
    mb_u32 i, c, g;
    job->nadd = 0; job->clear = 0; job->items = 0; job->params = 0; job->cleared = 0;
    if (which == 1)
    {
        struct mb_sheet *sh = mb_find(f, "shop_lineup");
        if (!sh || sh->ncols != 10) return 0;
        for (c = 0; c < 10; c++) if (sh->types[c] != zd_lineup_types[c]) return 0;
        job->sheet = sh; job->addcols = 8; job->clear = zd_clear;
        for (g = 0; g < 2; g++)
            for (i = 0; i < ZD_ITEMS; i++)
            {
                int *a = job->add[job->nadd];
                int recipe = own_recipes ? ZD_RECIPE0 + (int)i : zd_vanilla[i];
                int id = zd_groups[g] * 100000 + (own_recipes ? 99000 + (int)i : 90000 + recipe);
                if (!recipe || zd_has_lineup(f, sh, zd_groups[g], recipe) || zd_has_id(f, sh, id)) continue;
                a[0] = id; a[1] = zd_groups[g]; a[2] = 0; a[3] = recipe;
                a[4] = 0; a[5] = -1; a[6] = -1; a[7] = -1;   /* col 5: purchase limit, -1 = no limit */
                job->nadd++;
            }
        if (!th_plan(f, sh, items, job)) return 0;
        return 1;
    }
    if (which == 2)
    {
        struct mb_sheet *sh = mb_find(f, "develop_item");
        /* id, item, -, sort, ?, price, then 7 x (material, -, count) */
        if (!sh || sh->ncols != 27) return 0;
        for (c = 0; c < 27; c++)
            if (sh->types[c] != ((c == 2 || (c >= 7 && (c - 7) % 3 == 0)) ? MB_EMPTY : MB_INT)) return 0;
        job->sheet = sh; job->addcols = 27;
        for (i = 0; i < ZD_ITEMS; i++)
        {
            int *a = job->add[job->nadd];
            if (zd_has_id(f, sh, ZD_RECIPE0 + i)) continue;
            for (c = 0; c < 27; c++) a[c] = 0;
            a[0] = ZD_RECIPE0 + i; a[1] = 901 + i; a[3] = 1 + i; a[5] = 10000;
            job->nadd++;
        }
        return 1;
    }
    return 0;
}
