// SPDX-License-Identifier: GPL-3.0-or-later
/* Zudomon Digi-Egg shop, built into dinput8.dll (included by memhack.c).
 *
 * The game reads files from its .mvgl archives through two functions, found
 * by the same byte patterns that RyoTune's MVGL.FileLoader (DSTS.ModLoader)
 * uses: PackFileResource_GetFileSize and PackFileResource_ReadFile. Both get
 * a path such as "patch\data\shop.mbe". For data\shop.mbe and data\develop.mbe
 * of the archives app_0 and patch, the GetFileSize hook reads the original
 * table, lets mbepatch.h change it, keeps the result and reports its size; the
 * ReadFile hook then hands out the changed table. Everything else goes to the
 * game's own code untouched, and nothing on disk changes.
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
static DWORD sm_busy_tid;

struct sm_entry { char path[96]; long long orig_size; mb_u8 *data; mb_size len; };
static struct sm_entry sm_cache[8];
static int sm_ncache;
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

static void sm_build(const char *path, int which, long long size)
{
    struct sm_entry *e = sm_lookup(path);
    HANDLE heap = GetProcessHeap();
    mb_u8 *orig, *out; mb_size outlen = 0, len2 = 0; int i;
    if (e && e->orig_size == size) return;            /* already built */
    if (!e && sm_ncache >= 8) return;
    if (size <= 16 || size > 64ll * 1024 * 1024) return;
    orig = HeapAlloc(heap, 0, (SIZE_T)size);
    if (!orig) return;
    if (!sm_read_orig(path, orig, (unsigned)size))
    {
        SM_LOG("[shopmod] %s: reading the original failed - left alone\r\n", path);
        HeapFree(heap, 0, orig); return;
    }
    if (!mb_parse(&sm_file, orig, (mb_size)size) || !zd_prepare(&sm_file, which, &sm_job) ||
        !mb_rebuild(&sm_file, &sm_job, NULL, &outlen))
    {
        SM_LOG("[shopmod] %s: table not as expected - left alone\r\n", path);
        HeapFree(heap, 0, orig); return;
    }
    out = HeapAlloc(heap, 0, (SIZE_T)outlen);
    if (!out || !mb_rebuild(&sm_file, &sm_job, out, &len2) || len2 != outlen)
    {
        SM_LOG("[shopmod] %s: rebuild failed - left alone\r\n", path);
        if (out) HeapFree(heap, 0, out);
        HeapFree(heap, 0, orig); return;
    }
    HeapFree(heap, 0, orig);
    if (!e) e = &sm_cache[sm_ncache++];
    else if (e->data) HeapFree(heap, 0, e->data);
    for (i = 0; path[i] && i < (int)sizeof(e->path) - 1; i++) e->path[i] = sm_lower(path[i]);
    e->path[i] = 0;
    e->orig_size = size; e->data = out; e->len = outlen;
    SM_LOG("[shopmod] %s: %u -> %u bytes, %u rows added, %u Zudomon story locks removed\r\n",
         path, (unsigned)size, (unsigned)outlen, sm_job.nadd, sm_job.cleared);
}

static INT_PTR SM_ABI sm_size_hook(void *p1, const char *path, long long *size, void *p4, int p5)
{
    INT_PTR r = sm_size_orig(p1, path, size, p4, p5);
    int which = sm_which(path);
    if (sm_dbg_path(path) && InterlockedIncrement(&sm_dbgn) < 1500)
        SM_LOG("[shopmod] GetFileSize \"%s\" -> %d, %d bytes\r\n", path, (int)r, size ? (int)*size : -1);
    if (!which || !r || !size || *size <= 0) return r;
    EnterCriticalSection(&sm_lock);
    if (sm_busy_tid != GetCurrentThreadId())           /* not while we read the original */
    {
        struct sm_entry *e;
        sm_busy_tid = GetCurrentThreadId();
        sm_build(path, which, *size);
        sm_busy_tid = 0;
        if ((e = sm_lookup(path)) && e->orig_size == *size)
        {
            *size = (long long)e->len;
            if (sm_debug) SM_LOG("[shopmod] %s: size reported as %u\r\n", path, (unsigned)e->len);
        }
    }
    LeaveCriticalSection(&sm_lock);
    return r;
}

static unsigned char SM_ABI sm_read_hook(const char *path, void *buf, unsigned size)
{
    if (sm_dbg_path(path) && InterlockedIncrement(&sm_dbgn) < 1500)
        SM_LOG("[shopmod] ReadFile \"%s\" %u bytes\r\n", path, size);
    if (sm_which(path) && buf)
    {
        struct sm_entry *e; int done = 0;
        EnterCriticalSection(&sm_lock);
        if (sm_busy_tid != GetCurrentThreadId() && (e = sm_lookup(path)) && size >= e->len)
        {
            mb_cpy(buf, e->data, e->len);
            done = 1;
            if (sm_debug) SM_LOG("[shopmod] %s: patched table handed out\r\n", path);
        }
        LeaveCriticalSection(&sm_lock);
        if (done) return 1;
    }
    return sm_read_orig(path, buf, size);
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
