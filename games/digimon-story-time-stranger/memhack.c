// SPDX-License-Identifier: GPL-3.0-or-later
/* dinput8.dll proxy for Digimon Story Time Stranger under Madeira.
 * Loads the real dinput8 from the system folder and forwards to it; on load it
 * points the game's imports of GlobalMemoryStatusEx / GlobalMemoryStatus /
 * GetPhysicallyInstalledSystemMemory (and GetProcAddress lookups of them) at
 * versions that report at least 16 GB RAM, 8 GB of it free. Only the numbers
 * the game reads change. It also applies the DSTS-ResPatcher aspect fix in
 * memory and, in shopmod.c, the Zudomon Digi-Egg shop.
 * Log: memhack-log.txt next to this DLL. */
#include <windows.h>
#include "respatch_data.h"

#define GB (1024ull * 1024ull * 1024ull)
static HMODULE real, self;
static WCHAR logpath[MAX_PATH];
static int logged;
static volatile LONG log_force;   /* >0: write even when the log is full */
static HMODULE mods[512];

static void hlog(const char *fmt, ...)
{
    char buf[512]; va_list ap; DWORD n, w; HANDLE f;
    if (logged > 200 && !log_force) return;
    logged++;
    va_start(ap, fmt); n = wvsprintfA(buf, fmt, ap); va_end(ap);
    OutputDebugStringA(buf);
    f = CreateFileW(logpath, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, 0, NULL);
    if (f != INVALID_HANDLE_VALUE) { WriteFile(f, buf, n, &w, NULL); CloseHandle(f); }
}

static BOOL (WINAPI *real_GMSEx)(LPMEMORYSTATUSEX);
static void (WINAPI *real_GMS)(LPMEMORYSTATUS);
static BOOL (WINAPI *real_GPISM)(PULONGLONG);
static FARPROC (WINAPI *real_GPA)(HMODULE, LPCSTR);

static void raise(DWORDLONG *v, DWORDLONG min) { if (*v < min) *v = min; }

static BOOL WINAPI my_GMSEx(LPMEMORYSTATUSEX s)
{
    BOOL r = real_GMSEx(s);
    if (r)
    {
        DWORDLONG t = s->ullTotalPhys, a = s->ullAvailPhys, pf = s->ullAvailPageFile;
        raise(&s->ullTotalPhys, 16 * GB);
        raise(&s->ullAvailPhys, 8 * GB);
        raise(&s->ullTotalPageFile, 32 * GB);
        raise(&s->ullAvailPageFile, 16 * GB);
        s->dwMemoryLoad = (DWORD)((s->ullTotalPhys - s->ullAvailPhys) * 100 / s->ullTotalPhys);
        hlog("[memhack] GlobalMemoryStatusEx: total %u->%u MB, avail %u->%u MB, pagefile avail %u->%u MB\r\n",
             (unsigned)(t >> 20), (unsigned)(s->ullTotalPhys >> 20), (unsigned)(a >> 20),
             (unsigned)(s->ullAvailPhys >> 20), (unsigned)(pf >> 20), (unsigned)(s->ullAvailPageFile >> 20));
    }
    return r;
}

static void WINAPI my_GMS(LPMEMORYSTATUS s)
{
    real_GMS(s);
    s->dwTotalPhys = s->dwAvailPhys = s->dwTotalPageFile = s->dwAvailPageFile = (SIZE_T)8 * GB;
    s->dwTotalPhys = (SIZE_T)16 * GB; s->dwTotalPageFile = (SIZE_T)32 * GB;
    s->dwMemoryLoad = 50;
    hlog("[memhack] GlobalMemoryStatus called\r\n");
}

static BOOL WINAPI my_GPISM(PULONGLONG kb)
{
    BOOL r = real_GPISM ? real_GPISM(kb) : FALSE;
    if (kb) { if (!r || *kb < 16ull * 1024 * 1024) *kb = 16ull * 1024 * 1024; r = TRUE; }
    hlog("[memhack] GetPhysicallyInstalledSystemMemory -> 16 GB\r\n");
    return r;
}

static FARPROC WINAPI my_GPA(HMODULE m, LPCSTR name)
{
    if ((ULONG_PTR)name > 0xffff)
    {
        if (!lstrcmpA(name, "GlobalMemoryStatusEx")) return (FARPROC)my_GMSEx;
        if (!lstrcmpA(name, "GlobalMemoryStatus")) return (FARPROC)my_GMS;
        if (!lstrcmpA(name, "GetPhysicallyInstalledSystemMemory")) return (FARPROC)my_GPISM;
    }
    return real_GPA(m, name);
}

static int patch_module(HMODULE mod)
{
    BYTE *b = (BYTE *)mod; IMAGE_NT_HEADERS *nt; IMAGE_DATA_DIRECTORY *dir;
    IMAGE_IMPORT_DESCRIPTOR *d; int n = 0;
    if (((IMAGE_DOS_HEADER *)b)->e_magic != IMAGE_DOS_SIGNATURE) return 0;
    nt = (IMAGE_NT_HEADERS *)(b + ((IMAGE_DOS_HEADER *)b)->e_lfanew);
    dir = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir->VirtualAddress) return 0;
    for (d = (IMAGE_IMPORT_DESCRIPTOR *)(b + dir->VirtualAddress); d->Name; d++)
    {
        IMAGE_THUNK_DATA *names = (IMAGE_THUNK_DATA *)(b + (d->OriginalFirstThunk ? d->OriginalFirstThunk : d->FirstThunk));
        IMAGE_THUNK_DATA *iat = (IMAGE_THUNK_DATA *)(b + d->FirstThunk);
        for (; names->u1.AddressOfData; names++, iat++)
        {
            const char *fn; void *to = NULL; DWORD old;
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
            fn = (const char *)((IMAGE_IMPORT_BY_NAME *)(b + names->u1.AddressOfData))->Name;
            if (!lstrcmpA(fn, "GlobalMemoryStatusEx")) to = my_GMSEx;
            else if (!lstrcmpA(fn, "GlobalMemoryStatus")) to = my_GMS;
            else if (!lstrcmpA(fn, "GetPhysicallyInstalledSystemMemory")) to = my_GPISM;
            else if (!lstrcmpA(fn, "GetProcAddress")) to = my_GPA;
            if (!to) continue;
            if (VirtualProtect(&iat->u1.Function, sizeof(void *), PAGE_READWRITE, &old))
            {
                iat->u1.Function = (ULONG_PTR)to;
                VirtualProtect(&iat->u1.Function, sizeof(void *), old, &old);
                hlog("[memhack]   patched %s in %s\r\n", fn, (const char *)(b + d->Name));
                n++;
            }
        }
    }
    return n;
}


/* ---- DSTS-ResPatcher 1.3, applied in memory instead of to the EXE ---- */
static unsigned char *find_unique(unsigned char *base, const unsigned char *pat, unsigned len, int *count)
{
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    IMAGE_SECTION_HEADER *sec = IMAGE_FIRST_SECTION(nt);
    unsigned char *hit = NULL; unsigned i; *count = 0;
    for (i = 0; i < nt->FileHeader.NumberOfSections; i++)
    {
        unsigned char *p = base + sec[i].VirtualAddress;
        SIZE_T n = sec[i].Misc.VirtualSize, k, j;
        if (n < len) continue;
        for (k = 0; k + len <= n; k++)
        {
            if (p[k] != pat[0]) continue;
            for (j = 1; j < len && p[k + j] == pat[j]; j++) ;
            if (j == len) { if (!hit) hit = p + k; (*count)++; }
        }
    }
    return hit;
}

static void write_bytes(unsigned char *at, const void *src, SIZE_T len)
{
    DWORD old;
    if (VirtualProtect(at, len, PAGE_EXECUTE_READWRITE, &old))
    {
        unsigned char *d = at; const unsigned char *s = src; SIZE_T i;
        for (i = 0; i < len; i++) d[i] = s[i];
        VirtualProtect(at, len, old, &old);
        FlushInstructionCache(GetCurrentProcess(), at, len);
    }
}

static void respatch(HMODULE exe)
{
    /* resolution table: 18 x (int32 width, int32 height), index = resolution_type */
    static const int orig[18][2] = {
        {1280,720},{1280,800},{1366,768},{1440,900},{1600,900},{1600,1000},
        {1680,1050},{1920,1080},{1920,1200},{2048,1152},{2560,1080},{2560,1440},
        {2560,1600},{2880,1800},{3200,1800},{3440,1440},{3840,2160},{3840,2400} };
    /* menu entry -> what it renders: the iPad Air 11" shape (59:41), Madeira's 1152x800 screen */
    static const int set[][3] = { {1, 1152, 800} };
    unsigned char *base = (unsigned char *)exe, *table, *at;
    int count, i, missing = 0, done = 0;
    unsigned char *hits[sizeof(codepatches) / sizeof(codepatches[0])];

    table = find_unique(base, (const unsigned char *)orig, sizeof(orig), &count);
    if (table && count == 1)
    {
        for (i = 0; i < (int)(sizeof(set) / sizeof(set[0])); i++)
            write_bytes(table + 8 * set[i][0], &set[i][1], 8);
        hlog("[respatch] resolution table patched: menu 1280x800 -> 1152x800\r\n");
    }
    else hlog("[respatch] resolution table not found (%d hits) - left alone\r\n", count);

    /* aspect fix: all or nothing, each place found by its original bytes */
    for (i = 0; i < (int)(sizeof(codepatches) / sizeof(codepatches[0])); i++)
    {
        int c2;
        hits[i] = find_unique(base, codepatches[i].old, codepatches[i].len, &count);
        if (count != 1) hits[i] = NULL;
        if (count != 1)
        {
            find_unique(base, codepatches[i].new_, codepatches[i].len, &c2);
            if (c2 == 1) { done++; continue; }   /* already patched (a patched EXE) */
            hlog("[respatch] aspect fix: %s found %d times - aspect fix left out\r\n", codepatches[i].where, count);
            missing++;
        }
    }
    if (missing) return;
    for (i = 0; i < (int)(sizeof(codepatches) / sizeof(codepatches[0])); i++)
    {
        if ((at = hits[i])) { write_bytes(at, codepatches[i].new_, codepatches[i].len); done++; }
    }
    hlog("[respatch] aspect fix on: %d of %d places (16:10 base, Vert+, HUD, no cinema bars)\r\n",
         done, (int)(sizeof(codepatches) / sizeof(codepatches[0])));
}

#include "shopmod.c"

typedef HRESULT (WINAPI *DI8C)(HINSTANCE, DWORD, REFIID, LPVOID *, LPUNKNOWN);
typedef HRESULT (WINAPI *P0)(void);
typedef HRESULT (WINAPI *PGCO)(REFCLSID, REFIID, LPVOID *);
static FARPROC get(const char *n) { return real ? GetProcAddress(real, n) : NULL; }

__declspec(dllexport) HRESULT WINAPI DirectInput8Create(HINSTANCE h, DWORD v, REFIID r, LPVOID *o, LPUNKNOWN u)
{ DI8C f = (DI8C)get("DirectInput8Create"); return f ? f(h, v, r, o, u) : E_FAIL; }
__declspec(dllexport) HRESULT WINAPI DllCanUnloadNow(void)
{ P0 f = (P0)get("DllCanUnloadNow"); return f ? f() : S_FALSE; }
__declspec(dllexport) HRESULT WINAPI DllGetClassObject(REFCLSID c, REFIID r, LPVOID *o)
{ PGCO f = (PGCO)get("DllGetClassObject"); return f ? f(c, r, o) : CLASS_E_CLASSNOTAVAILABLE; }
__declspec(dllexport) HRESULT WINAPI DllRegisterServer(void)
{ P0 f = (P0)get("DllRegisterServer"); return f ? f() : E_FAIL; }
__declspec(dllexport) HRESULT WINAPI DllUnregisterServer(void)
{ P0 f = (P0)get("DllUnregisterServer"); return f ? f() : E_FAIL; }
__declspec(dllexport) void *WINAPI GetdfDIJoystick(void)
{ void *(WINAPI *f)(void) = (void *(WINAPI *)(void))get("GetdfDIJoystick"); return f ? f() : NULL; }

/* Optional add-ons next to this DLL: DigimonUpscale.dll (MetalFX upscaling, upscale/), and
   ReShade64.dll for anyone who wants to try ReShade. Each loads only if the file is there. */
static void load_addons(HINSTANCE inst)
{
    static const WCHAR *names[] = { L"DigimonUpscale.dll", L"ReShade64.dll" };
    WCHAR path[MAX_PATH], *p; DWORD i, k;
    for (k = 0; k < sizeof(names) / sizeof(names[0]); k++)
    {
        GetModuleFileNameW(inst, path, MAX_PATH);
        for (p = NULL, i = 0; path[i]; i++) if (path[i] == L'\\') p = &path[i];
        if (!p || (p - path) + 1 + lstrlenW(names[k]) >= MAX_PATH) continue;
        lstrcpyW(p + 1, names[k]);
        if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) continue;
        hlog("[memhack] add-on %d %s\r\n", (int)k, LoadLibraryW(path) ? "loaded" : "FAILED to load");
    }
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD why, LPVOID res)
{
    if (why == DLL_PROCESS_ATTACH)
    {
        WCHAR sys[MAX_PATH], *p; HMODULE k32 = GetModuleHandleA("kernel32.dll"); DWORD need = 0, i;
        BOOL (WINAPI *enummods)(HANDLE, HMODULE *, DWORD, LPDWORD);
        self = inst;
        DisableThreadLibraryCalls(inst);
        GetModuleFileNameW(inst, logpath, MAX_PATH);
        for (p = NULL, i = 0; logpath[i]; i++) if (logpath[i] == L'\\') p = &logpath[i];
        if (p) lstrcpyW(p + 1, L"memhack-log.txt");
        GetSystemDirectoryW(sys, MAX_PATH);
        lstrcatW(sys, L"\\dinput8.dll");
        real = LoadLibraryW(sys);
        hlog("[memhack] loaded; real dinput8 %s\r\n", real ? "found" : "NOT found");
        respatch(GetModuleHandleW(NULL));
        shopmod_install(GetModuleHandleW(NULL));
        real_GMSEx = (void *)GetProcAddress(k32, "GlobalMemoryStatusEx");
        real_GMS = (void *)GetProcAddress(k32, "GlobalMemoryStatus");
        real_GPISM = (void *)GetProcAddress(k32, "GetPhysicallyInstalledSystemMemory");
        real_GPA = (void *)GetProcAddress(k32, "GetProcAddress");
        /* the game and its own DLLs: everything outside the Windows folder */
        enummods = (void *)GetProcAddress(k32, "K32EnumProcessModules");
        if (enummods && enummods(GetCurrentProcess(), mods, sizeof(mods), &need))
        {
            WCHAR win[MAX_PATH], path[MAX_PATH]; UINT wl = GetWindowsDirectoryW(win, MAX_PATH);
            for (i = 0; i < need / sizeof(HMODULE) && i < 512; i++)
            {
                if (mods[i] == inst) continue;
                GetModuleFileNameW(mods[i], path, MAX_PATH);
                if (CompareStringW(LOCALE_INVARIANT, NORM_IGNORECASE, path, wl, win, wl) == CSTR_EQUAL) continue;
                patch_module(mods[i]);
            }
        }
        else patch_module(GetModuleHandleW(NULL));
        load_addons(inst);
    }
    return TRUE;
}
