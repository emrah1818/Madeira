// SPDX-License-Identifier: GPL-3.0-or-later
/* Zudomon Digi-Egg shop, built into dinput8.dll (included by memhack.c).
 *
 * The game reads files from its .mvgl archives through two functions, found
 * by the same byte patterns that RyoTune's MVGL.FileLoader (DSTS.ModLoader)
 * uses: PackFileResource_GetFileSize and PackFileResource_ReadFile. Both get
 * a path such as "patch/data/shop.mbe". For data/shop.mbe and data/develop.mbe
 * the DLL does what MVGL.FileLoader does with its mod tables: it reads the
 * table itself from the archive on disk (patch.*.mvgl next to the game, see
 * mvgl.h), rebuilds it with mbepatch.h, reports the new size in GetFileSize
 * and hands the table over in ReadFile without calling the game's read (that
 * one only finishes later, in the background - patching its buffer does not
 * work). If the archive's table does not have the size the game reports, or
 * anything else does not fit, the game gets its own table untouched.
 * Everything else goes to the game's own code, and nothing on disk changes.
 *
 * Turn it off: put an empty file shopmod-off.txt next to dinput8.dll. */
#include "mbepatch.h"
#include "mvgl.h"

#ifndef SM_ABI
#define SM_ABI   /* the host test sets __attribute__((ms_abi)) */
#endif
typedef unsigned char (SM_ABI *sm_readfile_fn)(const char *path, void *buf, unsigned size);
typedef INT_PTR (SM_ABI *sm_getsize_fn)(void *p1, const char *path, long long *size, void *p4, int p5);

static sm_readfile_fn sm_read_orig;
static sm_getsize_fn sm_size_orig;
static CRITICAL_SECTION sm_lock;

#define SM_NCACHE 16
/* one table the game asked for: built once from the archive on disk, then served */
struct sm_entry {
    char path[96];                /* lower case, backslashes */
    int state;                    /* 0 = not tried, 1 = built, 2 = failed */
    mb_size orig_size;            /* size of the table in the archive */
    mb_u8 *data; mb_size len;     /* the patched table */
    int told;                     /* size line logged */
};
static struct sm_entry sm_cache[SM_NCACHE];
static int sm_ncache;
static struct mb_file sm_file;
static struct mb_job sm_job;
static struct th_items sm_items;
static int sm_noquest, sm_nocards = 1;   /* theater-ohne-questitems.txt, theater-mit-karten.txt */

static void *sm_alloc(mb_size n) { return HeapAlloc(GetProcessHeap(), 0, (SIZE_T)n); }
static void sm_free(void *p) { HeapFree(GetProcessHeap(), 0, p); }

/* the unpacked table `name` (e.g. "data\shop.mbe") from archive `arch` (e.g.
 * "patch") on disk, or 0. want: the size the game reported, or 0 for any. */
static mb_u8 *sm_load(const char *arch, const char *name, mb_size want, mb_size *len, char *from, int fromlen);

/* all item IDs, from the game's item.mbe (same archive, patch, app_0) or item_ids.h */
static void sm_get_items(const char *arch, const char **src)
{
    const char *a[3]; int i; mb_size len; char from[160]; mb_u8 *d;
    a[0] = arch; a[1] = "patch"; a[2] = "app_0";
    for (i = 0; i < 3; i++)
    {
        int ok;
        if (!(d = sm_load(a[i], "data\\item.mbe", 0, &len, from, sizeof(from)))) continue;
        ok = mb_parse(&sm_file, d, len) && th_collect(&sm_file, &sm_items, sm_noquest, sm_nocards);
        sm_free(d);
        if (ok) { *src = "item.mbe"; return; }
    }
    th_collect(0, &sm_items, sm_noquest, sm_nocards);
    *src = "built-in list";
}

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

static struct sm_entry *sm_lookup(const char *path, int add)
{
    int i, j;
    struct sm_entry *e;
    for (i = 0; i < sm_ncache; i++)
    {
        for (j = 0; path[j] && sm_lower(path[j]) == sm_cache[i].path[j]; j++) ;
        if (!path[j] && !sm_cache[i].path[j]) return &sm_cache[i];
    }
    if (!add || sm_ncache >= SM_NCACHE) return NULL;
    for (j = 0; path[j]; j++) ;
    if (j >= (int)sizeof(sm_cache[0].path)) return NULL;
    e = &sm_cache[sm_ncache++];
    for (j = 0; path[j]; j++) e->path[j] = sm_lower(path[j]);
    e->path[j] = 0;
    return e;
}

/* Builds the patched table for path (once). want = the game's size, 0 = any.
 * Returns the entry if it is built and fits, else NULL. Call under sm_lock. */
static struct sm_entry *sm_get(const char *path, int which, mb_size want)
{
    struct sm_entry *e = sm_lookup(path, 1);
    char arch[64], from[160], dev[96];
    const char *name;
    mb_u8 *orig, *out;
    mb_size olen = 0, outlen = 0, len2 = 0;
    int i, own = 0;
    if (!e) return NULL;
    if (e->state == 0)
    {
        e->state = 2;
        /* archive = the part before the first slash: "patch/data/shop.mbe" -> patch */
        for (i = 0; e->path[i] && e->path[i] != '\\' && i < (int)sizeof(arch) - 1; i++) arch[i] = e->path[i];
        arch[i] = 0;
        if (e->path[i] != '\\' || !i) { SM_LOG("[shopmod] %s: no archive name in the path - left alone\r\n", path); return NULL; }
        name = e->path + i + 1;
        if (which == 1)
        {
            /* our recipes 9901-9916 only if develop.mbe of the same archive gets them */
            int n = 0, k;
            for (n = 0; e->path[n]; n++) ;
            for (k = 0; k < n - 8 && k < (int)sizeof(dev) - 12; k++) dev[k] = e->path[k];
            mb_cpy((mb_u8 *)dev + k, (const mb_u8 *)"develop.mbe", 12);
            {
                struct sm_entry *d = sm_get(dev, 2, 0);
                own = d && d->state == 1;
                e = sm_lookup(path, 0);           /* the table may have grown, not moved: same entry */
            }
        }
        from[0] = 0;
        if (!(orig = sm_load(arch, name, want, &olen, from, sizeof(from))))
        {
            SM_LOG("[shopmod] %s: not in the %s archive on disk (or another size)%s%s - left alone\r\n",
                   path, arch, from[0] ? ", " : "", from);
            return NULL;
        }
        e->orig_size = olen;
        if (which == 1)
        {
            const char *src;
            sm_get_items(arch, &src);
            SM_LOG("[shopmod] theater: %u items (%s)%s%s\r\n", sm_items.n, src,
                   sm_noquest ? ", without quest items" : "", sm_nocards ? ", without cards" : "");
        }
        if (!mb_parse(&sm_file, orig, olen) || !zd_prepare(&sm_file, which, own, &sm_items, &sm_job) ||
            !mb_rebuild(&sm_file, &sm_job, NULL, &outlen) || !(out = sm_alloc(outlen + 8)))
        {
            SM_LOG("[shopmod] %s: table not as expected - left alone\r\n", path);
            sm_free(orig);
            return NULL;
        }
        if (!mb_rebuild(&sm_file, &sm_job, out, &len2) || len2 != outlen)
        {
            SM_LOG("[shopmod] %s: rebuild failed - left alone\r\n", path);
            sm_free(out); sm_free(orig);
            return NULL;
        }
        sm_free(orig);
        e->data = out; e->len = outlen; e->state = 1;
        SM_LOG("[shopmod] %s: read from %s, %u -> %u bytes, %u rows added, %u story locks removed%s\r\n",
               path, from, (unsigned)olen, (unsigned)outlen, sm_job.nadd, sm_job.cleared,
               which == 1 ? (own ? ", own recipes (no materials)" : ", game recipes (with materials)") : "");
    }
    if (e->state != 1) return NULL;
    if (want && want != e->orig_size)
    {
        if (!e->told++) SM_LOG("[shopmod] %s: game has %u bytes, archive %u - left alone\r\n",
                               path, (unsigned)want, (unsigned)e->orig_size);
        return NULL;
    }
    return e;
}

/* GetFileSize: report the size of the patched table */
static INT_PTR SM_ABI sm_size_hook(void *p1, const char *path, long long *size, void *p4, int p5)
{
    INT_PTR r = sm_size_orig(p1, path, size, p4, p5);
    int which = sm_which(path);
    if (sm_dbg_path(path) && InterlockedIncrement(&sm_dbgn) < 1500)
        SM_LOG("[shopmod] GetFileSize \"%s\" -> %d, %d bytes\r\n", path, (int)r, size ? (int)*size : -1);
    if (!which || !r || !size || *size <= 16 || *size > 64ll * 1024 * 1024) return r;
    EnterCriticalSection(&sm_lock);
    {
        struct sm_entry *e = sm_get(path, which, (mb_size)*size);
        if (e)
        {
            if (e->told < 2) { e->told = 2; SM_LOG("[shopmod] %s: size %u reported as %u\r\n", path, (unsigned)*size, (unsigned)e->len); }
            *size = (long long)e->len;
        }
    }
    LeaveCriticalSection(&sm_lock);
    return r;
}

/* ReadFile: hand over the patched table ourselves, as MVGL.FileLoader does
 * with its files (the game's own read finishes later, in the background) */
static unsigned char SM_ABI sm_read_hook(const char *path, void *buf, unsigned size)
{
    int which = sm_which(path), done = 0;
    if (sm_dbg_path(path) && InterlockedIncrement(&sm_dbgn) < 1500)
        SM_LOG("[shopmod] ReadFile \"%s\" %u bytes\r\n", path, size);
    if (which && buf)
    {
        struct sm_entry *e;
        EnterCriticalSection(&sm_lock);
        if ((e = sm_lookup(path, 0)) && e->state == 1)
        {
            if (size >= e->len)
            {
                mb_cpy(buf, e->data, e->len);
                mb_zero((mb_u8 *)buf + e->len, size - e->len);
                done = 1;
                if (e->told < 3) { e->told = 3; SM_LOG("[shopmod] %s: patched table handed to the game\r\n", path); }
            }
            else if (e->told < 4) { e->told = 4; SM_LOG("[shopmod] %s: game wants %u bytes, table has %u - left alone\r\n", path, size, (unsigned)e->len); }
        }
        LeaveCriticalSection(&sm_lock);
    }
    return done ? 1 : sm_read_orig(path, buf, size);
}

#ifndef SHOPMOD_HOSTTEST
/* --- archives on disk ---------------------------------------------------- */
static int sm_rd(void *h, unsigned long long off, void *buf, unsigned n)
{
    LARGE_INTEGER li; DWORD got;
    li.QuadPart = (LONGLONG)off;
    if (!SetFilePointerEx((HANDLE)h, li, NULL, FILE_BEGIN)) return 0;
    while (n)
    {
        DWORD c = n > (1u << 30) ? (1u << 30) : n;
        if (!ReadFile((HANDLE)h, buf, c, &got, NULL) || got != c) return 0;
        buf = (mb_u8 *)buf + c; n -= c;
    }
    return 1;
}

struct sm_search { const char *arch, *name; mb_size want; mb_u8 *got; mb_size len; char *from; int fromlen; int tried; };

/* "patch.dx11.mvgl" for arch "patch": the part before the first dot, any case */
static int sm_is_arch(const WCHAR *f, const char *arch)
{
    int i, n;
    for (i = 0; arch[i]; i++) if (!f[i] || f[i] > 127 || sm_lower((char)f[i]) != arch[i]) return 0;
    if (f[i] != L'.') return 0;
    for (n = 0; f[n]; n++) ;
    return n >= 5 && sm_lower((char)f[n - 5]) == '.' && sm_lower((char)f[n - 4]) == 'm' && sm_lower((char)f[n - 3]) == 'v' &&
           sm_lower((char)f[n - 2]) == 'g' && sm_lower((char)f[n - 1]) == 'l';
}

static void sm_try(struct sm_search *s, const WCHAR *file)
{
    HANDLE h = CreateFileW(file, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    mb_u8 *d; mb_size len = 0; int i, k = 0;
    if (h == INVALID_HANDLE_VALUE) return;
    d = mv_extract(h, sm_rd, sm_alloc, sm_free, s->name, &len);
    CloseHandle(h);
    for (i = 0; file[i]; i++) if (file[i] == L'\\') k = i + 1;      /* file name for the log */
    for (i = 0; file[k + i] && i < s->fromlen - 1; i++) s->from[i] = file[k + i] < 128 ? (char)file[k + i] : '?';
    s->from[i] = 0;
    s->tried++;
    if (!d) return;
    if (s->want && len != s->want) { sm_free(d); return; }
    s->got = d; s->len = len;
}

/* dir: a MAX_PATH buffer holding a folder; looks at depth more levels below */
static void sm_walk(struct sm_search *s, WCHAR *dir, int depth)
{
    WIN32_FIND_DATAW fd; HANDLE f; int n = lstrlenW(dir), m;
    if (n + 3 >= MAX_PATH) return;
    lstrcpyW(dir + n, L"\\*");
    f = FindFirstFileW(dir, &fd);
    dir[n] = 0;
    if (f == INVALID_HANDLE_VALUE) return;
    do
    {
        if (fd.cFileName[0] == L'.') continue;
        m = lstrlenW(fd.cFileName);
        if (n + 1 + m >= MAX_PATH) continue;
        dir[n] = L'\\'; lstrcpyW(dir + n + 1, fd.cFileName);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { if (depth > 0) sm_walk(s, dir, depth - 1); }
        else if (sm_is_arch(fd.cFileName, s->arch)) sm_try(s, dir);
        dir[n] = 0;
    } while (!s->got && FindNextFileW(f, &fd));
    FindClose(f);
}

static mb_u8 *sm_load(const char *arch, const char *name, mb_size want, mb_size *len, char *from, int fromlen)
{
    struct sm_search s = { arch, name, want, 0, 0, from, fromlen, 0 };
    WCHAR dir[MAX_PATH]; int i, k = 0, up;
    if (!GetModuleFileNameW(NULL, dir, MAX_PATH)) return 0;
    /* the game's folder, then the one above it (as MVGL.FileLoader looks) */
    for (up = 0; up < 2 && !s.got; up++)
    {
        for (i = 0, k = 0; dir[i]; i++) if (dir[i] == L'\\' || dir[i] == L'/') k = i;
        if (!k) break;
        dir[k] = 0;
        sm_walk(&s, dir, 3);
    }
    if (!s.got) return 0;
    *len = s.len;
    return s.got;
}
#endif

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
#ifdef PC_BUILD
/* crash log: where in the EXE it happened and the EXE addresses on the stack; changes nothing */
static LONG CALLBACK sm_crash(EXCEPTION_POINTERS *x)
{
    static volatile LONG n;
    unsigned long long b = (unsigned long long)GetModuleHandleW(NULL), e, ip = x->ContextRecord->Rip, *sp = (unsigned long long *)x->ContextRecord->Rsp;
    DWORD c = x->ExceptionRecord->ExceptionCode; MEMORY_BASIC_INFORMATION m; int i, k = 0;
    if ((c != 0xC0000005 && c != 0xC0000374 && c != 0xC0000409 && c != 0xC000001D && c != 0xC0000094) || InterlockedIncrement(&n) > 6) return EXCEPTION_CONTINUE_SEARCH;
    e = b + ((IMAGE_NT_HEADERS *)(b + ((IMAGE_DOS_HEADER *)b)->e_lfanew))->OptionalHeader.SizeOfImage;
    SM_LOG("[crash] code %08x at %s+0x%x%08x, access %d of 0x%x%08x\r\n", (unsigned)c, ip >= b && ip < e ? "game" : "abs",
           (unsigned)((ip >= b && ip < e ? ip - b : ip) >> 32), (unsigned)(ip >= b && ip < e ? ip - b : ip),
           (int)x->ExceptionRecord->ExceptionInformation[0], (unsigned)(x->ExceptionRecord->ExceptionInformation[1] >> 32), (unsigned)x->ExceptionRecord->ExceptionInformation[1]);
    if (c == 0xC0000005 && VirtualQuery(sp, &m, sizeof(m)) && m.State == MEM_COMMIT && !(m.Protect & (PAGE_GUARD | PAGE_NOACCESS)))
        for (i = 0; i < 400 && k < 16 && (char *)(sp + i + 1) <= (char *)m.BaseAddress + m.RegionSize; i++)
            if (sp[i] > b && sp[i] < e) { SM_LOG("[crash]   stack game+0x%x\r\n", (unsigned)(sp[i] - b)); k++; }
    return EXCEPTION_CONTINUE_SEARCH;
}
#endif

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
    if (p) lstrcpyW(p + 1, L"theater-ohne-questitems.txt");
    sm_noquest = GetFileAttributesW(off) != INVALID_FILE_ATTRIBUTES;
    if (p) lstrcpyW(p + 1, L"theater-mit-karten.txt");
    sm_nocards = GetFileAttributesW(off) == INVALID_FILE_ATTRIBUTES;
    rd = sm_scan(base, p_read, 13, &nrd);
    for (i = 0; i < 2 && !sz; i++) sz = sm_scan(base, p_size[i], 31, &nsz);
    if (!rd || !sz)
    {
        SM_LOG("[shopmod] file functions not found (ReadFile %d, GetFileSize %d hits) - shop mod off\r\n", nrd, nsz);
        return;
    }
    InitializeCriticalSection(&sm_lock);
    if (!(sm_read_orig = (sm_readfile_fn)sm_hook(rd, 13, (void *)sm_read_hook)) ||
        !(sm_size_orig = (sm_getsize_fn)sm_hook(sz, 16, (void *)sm_size_hook)))
    {
        SM_LOG("[shopmod] hook failed - shop mod off\r\n");
        return;
    }
#ifdef PC_BUILD
    AddVectoredExceptionHandler(0, sm_crash);
#endif
    SM_LOG("[shopmod] on: ReadFile at +0x%x (%d hits), GetFileSize at +0x%x (%d hits)\r\n",
         (unsigned)(rd - base), nrd, (unsigned)(sz - base), nsz);
}
#endif
