// SPDX-License-Identifier: GPL-3.0-or-later
/* Zudomon Digi-Egg shop, built into dinput8.dll (included by memhack.c).
 *
 * The game reads files from its .mvgl archives through two functions, found
 * by the same byte patterns that RyoTune's MVGL.FileLoader (DSTS.ModLoader)
 * uses: PackFileResource_GetFileSize and PackFileResource_ReadFile. Both get
 * a path such as "patch/data/shop.mbe". For data/shop.mbe and data/develop.mbe
 * the GetFileSize hook reports SM_MARGIN bytes more than the real size, so the
 * game's buffer has room for the added rows. The ReadFile hook lets the game
 * read the real table into that buffer, then mbepatch.h rebuilds it in place
 * and the rest is zeroed. (Reading the table already inside GetFileSize fails:
 * the game only serves it in its own read.) Everything else goes to the game's
 * own code untouched, and nothing on disk changes.
 *
 * Turn it off: put an empty file shopmod-off.txt next to dinput8.dll. */
#include "mbepatch.h"

#ifndef SM_ABI
#define SM_ABI   /* the host test sets __attribute__((ms_abi)) */
#endif
typedef unsigned char (SM_ABI *sm_readfile_fn)(const char *path, void *buf, unsigned size);
typedef INT_PTR (SM_ABI *sm_getsize_fn)(void *p1, const char *path, long long *size, void *p4, int p5);

static sm_readfile_fn sm_read_orig;
static sm_getsize_fn sm_size_orig;
static CRITICAL_SECTION sm_lock;

#define SM_MARGIN 4096    /* room reported on top of the table for the added rows */
struct sm_entry { char path[96]; long long orig_size; };
static struct sm_entry sm_cache[16];
static int sm_ncache;
static int sm_dev_ok;            /* develop.mbe got recipes 9901-9916 */
static struct mb_file sm_file;
static struct mb_job sm_job;

static char sm_lower(char c) { return (c >= 'A' && c <= 'Z') ? c + 32 : (c == '/' ? '\\' : c); }

static int sm_debug;            /* shopmod-debug.txt: log the data tables the game asks for */
static volatile LONG sm_dbgn;
/* shop lines are always written, even when the log is full of other things */
#define SM_LOG(...) do { InterlockedIncrement(&log_force); hlog(__VA_ARGS__); InterlockedDecrement(&log_force); } while (0)

/* debug: every path with "data/" or "shop"/"develop" in it (not images or text) */
static int sm_dbg_path(const char *p)
{
    int i;
    if (!sm_debug || !p) return 0;
    for (i = 0; p[i]; i++)
    {
        if ((p[i] == '/' || p[i] == '\\') && p[i + 1] == 'd' && p[i + 2] == 'a' && p[i + 3] == 't' &&
            p[i + 4] == 'a' && (p[i + 5] == '/' || p[i + 5] == '\\')) return 1;
        if (sm_lower(p[i]) == 's' && sm_lower(p[i + 1]) == 'h' && sm_lower(p[i + 2]) == 'o' && sm_lower(p[i + 3]) == 'p') return 1;
        if (sm_lower(p[i]) == 'd' && sm_lower(p[i + 1]) == 'e' && sm_lower(p[i + 2]) == 'v' && sm_lower(p[i + 3]) == 'e') return 1;
    }
    return 0;
}

/* 1 = shop.mbe, 2 = develop.mbe, 0 = not ours. Matches "...\\data\\shop.mbe" with any
 * archive in front (app_0, patch, ...) or none, / or \\, any case. */
static int sm_which(const char *path)
{
    static const char *const names[] = { "data\\shop.mbe", "data\\develop.mbe" };
    int i, j, n;
    if (!path) return 0;
    for (n = 0; path[n]; n++) ;
    for (i = 0; i < 2; i++)
    {
        int m = 0; const char *t;
        while (names[i][m]) m++;
        if (n < m) continue;
        t = path + n - m;
        for (j = 0; j < m && sm_lower(t[j]) == names[i][j]; j++) ;
        if (j == m && (n == m || t[-1] == '\\' || t[-1] == '/')) return i + 1;
    }
    return 0;
}

static struct sm_entry *sm_lookup(const char *path)
{
    int i, j;
    for (i = 0; i < sm_ncache; i++)
    {
        for (j = 0; path[j] && sm_lower(path[j]) == sm_cache[i].path[j]; j++) ;
        if (!path[j] && !sm_cache[i].path[j]) return &sm_cache[i];
    }
    return NULL;
}

/* GetFileSize: remember the real size, report SM_MARGIN more */
static INT_PTR SM_ABI sm_size_hook(void *p1, const char *path, long long *size, void *p4, int p5)
{
    INT_PTR r = sm_size_orig(p1, path, size, p4, p5);
    int which = sm_which(path);
    if (sm_dbg_path(path) && InterlockedIncrement(&sm_dbgn) < 1500)
        SM_LOG("[shopmod] GetFileSize \"%s\" -> %d, %d bytes\r\n", path, (int)r, size ? (int)*size : -1);
    if (!which || !r || !size || *size <= 16 || *size > 64ll * 1024 * 1024) return r;
    EnterCriticalSection(&sm_lock);
    {
        struct sm_entry *e = sm_lookup(path); int i;
        if (!e && sm_ncache < 16)
        {
            e = &sm_cache[sm_ncache++];
            for (i = 0; path[i] && i < (int)sizeof(e->path) - 1; i++) e->path[i] = sm_lower(path[i]);
            e->path[i] = 0;
        }
        if (e)
        {
            e->orig_size = *size;
            *size += SM_MARGIN;
            SM_LOG("[shopmod] %s: size %u reported as %u\r\n", path, (unsigned)e->orig_size, (unsigned)*size);
        }
    }
    LeaveCriticalSection(&sm_lock);
    return r;
}

/* ReadFile: let the game read the real table into its buffer, then rebuild it in place */
static unsigned char SM_ABI sm_read_hook(const char *path, void *buf, unsigned size)
{
    int which = sm_which(path);
    struct sm_entry *e = NULL; long long orig = 0;
    unsigned char r;
    mb_u8 *b = buf, *copy;
    mb_size outlen = 0, len2 = 0;
    HANDLE heap = GetProcessHeap();
    if (sm_dbg_path(path) && InterlockedIncrement(&sm_dbgn) < 1500)
        SM_LOG("[shopmod] ReadFile \"%s\" %u bytes\r\n", path, size);
    if (which && buf)
    {
        EnterCriticalSection(&sm_lock);
        if ((e = sm_lookup(path))) orig = e->orig_size;
        LeaveCriticalSection(&sm_lock);
    }
    if (!e || size != (unsigned)(orig + SM_MARGIN)) return sm_read_orig(path, buf, size);

    r = sm_read_orig(path, buf, (unsigned)orig);
    mb_zero(b + orig, SM_MARGIN);
    SM_LOG("[shopmod] %s: game read %u bytes -> %d, starts %02x %02x %02x %02x\r\n",
           path, (unsigned)orig, (int)r, b[0], b[1], b[2], b[3]);
    if (mb_rd(b) != 0x41505845) return r;          /* no EXPA: nothing read, leave it */

    EnterCriticalSection(&sm_lock);                /* sm_file / sm_job are shared */
    copy = HeapAlloc(heap, 0, (SIZE_T)orig);
    if (!copy) { LeaveCriticalSection(&sm_lock); return r; }
    mb_cpy(copy, b, orig);
    if (!mb_parse(&sm_file, copy, (mb_size)orig) || !zd_prepare(&sm_file, which, sm_dev_ok, &sm_job) ||
        !mb_rebuild(&sm_file, &sm_job, NULL, &outlen) || outlen > (mb_size)size)
        SM_LOG("[shopmod] %s: table not as expected - left alone\r\n", path);
    else if (!mb_rebuild(&sm_file, &sm_job, b, &len2) || len2 != outlen)
    {
        mb_cpy(b, copy, orig);                     /* put the original back */
        mb_zero(b + orig, SM_MARGIN);
        SM_LOG("[shopmod] %s: rebuild failed - left alone\r\n", path);
    }
    else
    {
        mb_zero(b + outlen, size - outlen);
        if (which == 2) sm_dev_ok = 1;
        SM_LOG("[shopmod] %s: %u -> %u bytes, %u rows added, %u Zudomon story locks removed%s\r\n",
               path, (unsigned)orig, (unsigned)outlen, sm_job.nadd, sm_job.cleared,
               which == 1 ? (sm_dev_ok ? ", own recipes (no materials)" : ", game recipes (with materials)") : "");
    }
    HeapFree(heap, 0, copy);
    LeaveCriticalSection(&sm_lock);
    return r;
}

#ifndef SHOPMOD_HOSTTEST
/* first match of pat (0x100 = any byte) in the EXE's sections, like Reloaded's scanner */
static unsigned char *sm_scan(unsigned char *base, const unsigned short *pat, unsigned len, int *count)
{
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    IMAGE_SECTION_HEADER *sec = IMAGE_FIRST_SECTION(nt);
    unsigned char *hit = NULL; unsigned i; *count = 0;
    for (i = 0; i < nt->FileHeader.NumberOfSections; i++)
    {
        unsigned char *p = base + sec[i].VirtualAddress;
        SIZE_T n = sec[i].Misc.VirtualSize, k, j;
        if (!(sec[i].Characteristics & IMAGE_SCN_MEM_EXECUTE) || n < len) continue;
        for (k = 0; k + len <= n; k++)
        {
            for (j = 0; j < len && (pat[j] > 0xff || p[k + j] == pat[j]); j++) ;
            if (j == len) { if (!hit) hit = p + k; (*count)++; }
        }
    }
    return hit;
}
#endif

/* jump from fn to hook (mov rax, imm64; jmp rax - rax is free at a function's
 * start); the first `steal` bytes, whole position-independent instructions,
 * move into a trampoline that jumps back. Returns the trampoline. */
static void *sm_hook(unsigned char *fn, unsigned steal, void *hook)
{
    unsigned char *t = VirtualAlloc(NULL, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    unsigned char jmp[32]; unsigned long long back = (unsigned long long)(fn + steal), to = (unsigned long long)hook;
    unsigned i;
    if (!t || steal < 12 || steal > 20) return NULL;
    mb_cpy(t, fn, steal);
    t[steal] = 0x48; t[steal + 1] = 0xB8;
    for (i = 0; i < 8; i++) t[steal + 2 + i] = (unsigned char)(back >> (8 * i));
    t[steal + 10] = 0xFF; t[steal + 11] = 0xE0;
    FlushInstructionCache(GetCurrentProcess(), t, 64);
    jmp[0] = 0x48; jmp[1] = 0xB8;
    for (i = 0; i < 8; i++) jmp[2 + i] = (unsigned char)(to >> (8 * i));
    jmp[10] = 0xFF; jmp[11] = 0xE0;
    for (i = 12; i < steal; i++) jmp[i] = 0x90;
    write_bytes(fn, jmp, steal);
    return t;
}

#ifndef SHOPMOD_HOSTTEST
static void shopmod_install(HMODULE exe)
{
    /* MVGL.FileLoader scans.ini of DSTS.ModLoader; GetFileSize: current and older game version */
    static const unsigned short p_read[] = { 0x41,0x54,0x41,0x56,0x41,0x57,0x48,0x81,0xEC,0xB0,0x01,0x00,0x00 };
    static const unsigned short p_size[2][31] = {
        { 0x48,0x89,0x5C,0x24,0x100,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57,
          0x48,0x8D,0xAC,0x24,0x100,0x100,0x100,0x100,0x48,0x81,0xEC,0xC0,0x02,0x00,0x00 },
        { 0x48,0x89,0x5C,0x24,0x100,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57,
          0x48,0x8D,0xAC,0x24,0x100,0x100,0x100,0x100,0x48,0x81,0xEC,0x20,0x06,0x00,0x00 } };
    unsigned char *base = (unsigned char *)exe, *rd, *sz = NULL;
    int nrd, nsz = 0, i;
    WCHAR off[MAX_PATH], *p = NULL;

    lstrcpyW(off, logpath);
    for (i = 0; off[i]; i++) if (off[i] == L'\\') p = &off[i];
    if (p) lstrcpyW(p + 1, L"shopmod-off.txt");
    SM_LOG("[shopmod] start\r\n");
    if (p) lstrcpyW(p + 1, L"shopmod-debug.txt");
    if (GetFileAttributesW(off) != INVALID_FILE_ATTRIBUTES) { sm_debug = 1; SM_LOG("[shopmod] debug on (data tables only)\r\n"); }
    if (p) lstrcpyW(p + 1, L"shopmod-off.txt");
    if (GetFileAttributesW(off) != INVALID_FILE_ATTRIBUTES)
    {
        SM_LOG("[shopmod] shopmod-off.txt found - Zudomon shop left as it is\r\n");
        return;
    }
    rd = sm_scan(base, p_read, 13, &nrd);
    for (i = 0; i < 2 && !sz; i++) sz = sm_scan(base, p_size[i], 31, &nsz);
    if (!rd || !sz)
    {
        SM_LOG("[shopmod] file functions not found (ReadFile %d, GetFileSize %d hits) - shop mod off\r\n", nrd, nsz);
        return;
    }
    InitializeCriticalSection(&sm_lock);
    /* ReadFile first: the GetFileSize hook calls the original ReadFile */
    if (!(sm_read_orig = (sm_readfile_fn)sm_hook(rd, 13, (void *)sm_read_hook)) ||
        !(sm_size_orig = (sm_getsize_fn)sm_hook(sz, 16, (void *)sm_size_hook)))
    {
        SM_LOG("[shopmod] hook failed - shop mod off\r\n");
        return;
    }
    SM_LOG("[shopmod] on: ReadFile at +0x%x (%d hits), GetFileSize at +0x%x (%d hits)\r\n",
         (unsigned)(rd - base), nrd, (unsigned)(sz - base), nsz);
}
#endif
