// DigimonUpscale: temporal upscaling for Digimon Story Time Stranger on Madeira (Wine + DXMT),
// with Apple's MetalFX Temporal scaler in place of the game's TAA. No ReShade.
//
// A port of DigimonDLSS 1.0.5 by GreatDanish (MIT, LICENSE-DigimonDLSS.txt,
// github.com/GreatDanish1026/DigimonDLSS): the TAA pass, the engine's dynamic-resolution rates,
// the camera jitter on the scene's viewports, the motion vectors rebuilt from depth
// (motion.hlsl) and RCAS (rcas.hlsl) are its work. What is different here:
//   - ReShade's add-on events are replaced by this DLL's own hooks on the D3D11 device, its
//     contexts and the DXGI swap chain (vtable entries, patched once per class);
//   - DLSS and FSR are replaced by DXMT's IMTLD3D11ContextExt1::TemporalUpscale (MetalFX
//     Temporal), the call DXMT's own nvngx.dll makes for a game's DLSS;
//   - settings live in DigimonUpscale.ini next to the exe (read again when it changes), and
//     L3 + R3 held on the controller steps through the modes.
// Loaded by the Digimon dinput8.dll (memhack.c) when DigimonUpscale.dll is in the game folder.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <dxgi1_6.h>

#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "dxbc.hpp"
#include "motion_cs.h"
#include "rcas_cs.h"
#include "copy_cs.h"

#define DU_VERSION "0.2.2"

// ---------------------------------------------------------------- DXMT's private interface
// (dxmt/src/d3d11/d3d11_interfaces.hpp)

struct MTL_TEMPORAL_UPSCALE_D3D11_DESC {
    UINT InputContentWidth;
    UINT InputContentHeight;
    BOOL AutoExposure;
    BOOL InReset;
    BOOL DepthReversed;
    BOOL MotionVectorInDisplayRes;
    ID3D11Resource* Color;
    ID3D11Resource* Depth;
    ID3D11Resource* MotionVector;
    ID3D11Resource* Output;
    FLOAT MotionVectorScaleX;
    FLOAT MotionVectorScaleY;
    FLOAT PreExposure;
    ID3D11Resource* ExposureTexture;
    FLOAT JitterOffsetX;
    FLOAT JitterOffsetY;
};

struct IMTLD3D11ContextExt : public IUnknown {
    virtual void STDMETHODCALLTYPE TemporalUpscale(const MTL_TEMPORAL_UPSCALE_D3D11_DESC* pDesc) = 0;
    virtual void STDMETHODCALLTYPE BeginUAVOverlap() = 0;
    virtual void STDMETHODCALLTYPE EndUAVOverlap() = 0;
};
struct IMTLD3D11ContextExt1 : public IMTLD3D11ContextExt {
    virtual HRESULT STDMETHODCALLTYPE CheckFeatureSupport(UINT Feature, void* pData, UINT Size) = 0;
};
static const GUID IID_MTLContextExt1 = {0x19a8e35a, 0x38be, 0x418f, {0x94, 0xe3, 0x9f, 0x73, 0x23, 0x93, 0x68, 0x70}};

namespace {

// ---------------------------------------------------------------- logging

std::mutex g_logMutex;
FILE* g_log = nullptr;
std::wstring g_exeDir;
DWORD g_start = 0;

void Log(const char* fmt, ...) {
    std::lock_guard<std::mutex> lock(g_logMutex);
    if (!g_log) return;
    fprintf(g_log, "[%7.2f] ", (GetTickCount() - g_start) / 1000.0);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(g_log, fmt, ap);
    va_end(ap);
    fputc('\n', g_log);
    fflush(g_log);
}

thread_local bool t_busy = false;

// How often each hook ran (logged by the heartbeat thread).
enum { C_CreatePs, C_CreateVs, C_CreateSampler, C_CreateDeferred, C_SwapChain, C_Present, C_ImmDraw, C_DefDraw,
       C_Viewports, C_Exec, C_Finish, C_Taa, C_TaaBindImm, C_TaaBindDef, C_CreateCs, C_CsSet, C_TaaCsSet, C_Dispatch, C_TaaPassRun, C_TaaPassOn, C_JitterPassRun, C_Count };
const char* const kCounterNames[C_Count] = {"CreatePixelShader", "CreateVertexShader", "CreateSamplerState",
    "CreateDeferredContext", "swap chains", "Present", "draws (main)", "draws (deferred)", "RSSetViewports",
    "ExecuteCommandList", "FinishCommandList", "TAA passes", "TAA shader set (main)", "TAA shader set (deferred)", "CreateComputeShader", "CSSetShader",
    "TAA-like compute shader set", "Dispatch", "game TAA pass called", "game TAA pass enabled", "game jitter pass called"};
std::atomic<uint64_t> g_count[C_Count];
inline void Count(int c) { g_count[c].fetch_add(1, std::memory_order_relaxed); }  // this DLL's own D3D11 calls: the hooks pass them through

template <typename T>
void SafeRelease(T*& p) {
    if (p) p->Release();
    p = nullptr;
}

// ---------------------------------------------------------------- settings (DigimonUpscale.ini)

struct ModeInfo {
    const char* name;
    float scale;
};
const ModeInfo kModes[] = {{"Native AA (100%)", 1.0f},
                           {"Quality (67%)", 2.0f / 3.0f},
                           {"Balanced (58%)", 0.58f},
                           {"Performance (50%)", 0.5f},
                           {"Ultra Performance (33%)", 1.0f / 3.0f}};
constexpr int kModeCount = 5;

struct Settings {
    bool enabled = true;
    int mode = 1;
    float sharpness = 0.0f;
    bool jitter = true;
    bool flipX = false, flipY = false;
    bool biasMask = true;
    bool textureDetail = true;
    bool padToggle = true;
    int videoMemoryMB = 0;
    bool forceGameTaa = true;  // run the game's TAA pass even when its check says no  // reported to the game; 0 keeps what DXMT says
} g_cfg;

std::wstring IniPath() { return g_exeDir + L"DigimonUpscale.ini"; }

void WriteDefaultIni() {
    const std::wstring p = IniPath();
    if (GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES) return;
    if (FILE* f = _wfopen(p.c_str(), L"w")) {
        fputs("; DigimonUpscale: MetalFX Temporal in place of the game's TAA (Madeira).\n"
              "; Read again a moment after it changes. Controller: hold L3 + R3 to step through the modes.\n"
              "[DigimonUpscale]\n"
              "; 1 = on, 0 = the game's own TAA\n"
              "Enabled=1\n"
              "; 0 = Native AA (100%), 1 = Quality (67%), 2 = Balanced (58%), 3 = Performance (50%), 4 = Ultra Performance (33%)\n"
              "Mode=1\n"
              "; 0.0 (off) to 1.0: AMD RCAS sharpening after the upscale\n"
              "Sharpness=0.0\n"
              "; sub-pixel camera jitter (MetalFX needs it for detail)\n"
              "Jitter=1\n"
              "; only if the image shakes or looks soft\n"
              "FlipJitterX=0\n"
              "FlipJitterY=0\n"
              "; sharper textures when upscaling (mip bias)\n"
              "TextureDetail=1\n"
              "; objects the game keeps out of its TAA are taken mostly from the current frame\n"
              "BiasMask=1\n"
              "; L3 + R3 steps through Off, the modes and back\n"
              "PadToggle=1\n"
              "; Video memory (MB) the game is told about; 0 = as DXMT says (1024). Raising it\n"
              "; did not bring the game's TAA back on the iPad.\n"
              "VideoMemoryMB=0\n"
              "; On the iPad the game's TAA pass is called every frame but its check says no.\n"
              "; 1 = run it anyway (this mod needs it), 0 = leave the game's choice.\n"
              "ForceGameTaa=1\n",
              f);
        fclose(f);
    }
}

int IniInt(const wchar_t* key, int dflt) {
    return static_cast<int>(GetPrivateProfileIntW(L"DigimonUpscale", key, dflt, IniPath().c_str()));
}

void LoadSettings() {
    g_cfg.enabled = IniInt(L"Enabled", 1) != 0;
    g_cfg.mode = IniInt(L"Mode", 1);
    wchar_t buf[32] = {};
    GetPrivateProfileStringW(L"DigimonUpscale", L"Sharpness", L"0", buf, 32, IniPath().c_str());
    g_cfg.sharpness = static_cast<float>(_wtof(buf));
    g_cfg.jitter = IniInt(L"Jitter", 1) != 0;
    g_cfg.flipX = IniInt(L"FlipJitterX", 0) != 0;
    g_cfg.flipY = IniInt(L"FlipJitterY", 0) != 0;
    g_cfg.textureDetail = IniInt(L"TextureDetail", 1) != 0;
    g_cfg.biasMask = IniInt(L"BiasMask", 1) != 0;
    g_cfg.padToggle = IniInt(L"PadToggle", 1) != 0;
    g_cfg.videoMemoryMB = IniInt(L"VideoMemoryMB", 0);
    g_cfg.forceGameTaa = IniInt(L"ForceGameTaa", 1) != 0;
    if (g_cfg.mode < 0 || g_cfg.mode >= kModeCount) g_cfg.mode = 1;
    if (!(g_cfg.sharpness >= 0.0f && g_cfg.sharpness <= 1.0f)) g_cfg.sharpness = 0.0f;
    Log("settings: %s, mode %s, sharpness %.2f, jitter %d (flip %d/%d), texture detail %d, bias mask %d, pad %d",
        g_cfg.enabled ? "on" : "off (game TAA)", kModes[g_cfg.mode].name, g_cfg.sharpness, g_cfg.jitter, g_cfg.flipX,
        g_cfg.flipY, g_cfg.textureDetail, g_cfg.biasMask, g_cfg.padToggle);
}

FILETIME g_iniTime = {};
bool IniChanged() {
    WIN32_FILE_ATTRIBUTE_DATA a = {};
    if (!GetFileAttributesExW(IniPath().c_str(), GetFileExInfoStandard, &a)) return false;
    if (CompareFileTime(&a.ftLastWriteTime, &g_iniTime) == 0) return false;
    const bool first = g_iniTime.dwLowDateTime == 0 && g_iniTime.dwHighDateTime == 0;
    g_iniTime = a.ftLastWriteTime;
    return !first;
}

void SaveModeToIni() {
    WritePrivateProfileStringW(L"DigimonUpscale", L"Enabled", g_cfg.enabled ? L"1" : L"0", IniPath().c_str());
    wchar_t m[8];
    swprintf(m, 8, L"%d", g_cfg.mode);
    WritePrivateProfileStringW(L"DigimonUpscale", L"Mode", m, IniPath().c_str());
    IniChanged();  // our own write: not a change to read back
}

// ---------------------------------------------------------------- vtable hooks
//
// D3D11 objects of one class share a vtable, so an entry is patched once per class (DXMT's
// immediate and deferred contexts are two classes). Each hook finds the class's original
// function by the object's vtable.

constexpr int kSlots = 160;
struct Table {
    void** vtbl = nullptr;
    void* orig[kSlots] = {};
};
constexpr int kTables = 64;
Table g_tables[kTables];
std::atomic<int> g_tableCount{0};
std::mutex g_hookMutex;

Table* FindTable(void** vtbl) {
    const int n = g_tableCount.load(std::memory_order_acquire);
    for (int i = 0; i < n; ++i)
        if (g_tables[i].vtbl == vtbl) return &g_tables[i];
    return nullptr;
}

template <typename F>
F Orig(void* obj, int slot) {
    Table* t = FindTable(*reinterpret_cast<void***>(obj));
    return t ? reinterpret_cast<F>(t->orig[slot]) : nullptr;
}

// Hooks `slots` of obj. First in its class's vtable (all objects of the class at once); where
// that table can't be written -- under Madeira, a native DLL's tables sit in its read-only
// executable copy, and a write there is quietly lost -- obj gets its own copy of the table
// with the hooks in it, as Madeira's DXGI factory does for its x64 entries. The copy keeps
// the two words before the address point (offset to top, RTTI) and the rest of the table.
constexpr int kCopyMax = 400;
void Hook(void* obj, std::initializer_list<std::pair<int, void*>> slots, const char* what) {
    std::lock_guard<std::mutex> lock(g_hookMutex);
    void** vtbl = *reinterpret_cast<void***>(obj);
    if (FindTable(vtbl)) return;
    const int n = g_tableCount.load();
    if (n >= kTables) {
        Log("%s not hooked: table list full", what);
        return;
    }
    Table& t = g_tables[n];
    for (auto& s : slots) t.orig[s.first] = vtbl[s.first];
    int patched = 0, stuck = 0;
    for (auto& s : slots) {
        DWORD old;
        if (VirtualProtect(&vtbl[s.first], sizeof(void*), PAGE_EXECUTE_READWRITE, &old)) {
            vtbl[s.first] = s.second;
            VirtualProtect(&vtbl[s.first], sizeof(void*), old, &old);
            ++patched;
            if (*static_cast<void* volatile*>(&vtbl[s.first]) == s.second) ++stuck;
        }
    }
    if (stuck == static_cast<int>(slots.size())) {
        t.vtbl = vtbl;
        g_tableCount.store(n + 1, std::memory_order_release);
        Log("hooked %s: %d entries in its class table %p", what, stuck, (void*)vtbl);
        return;
    }
    // Undo what did stick, then give the object a table of its own.
    for (auto& s : slots) {
        if (*static_cast<void* volatile*>(&vtbl[s.first]) != s.second) continue;
        DWORD old;
        if (VirtualProtect(&vtbl[s.first], sizeof(void*), PAGE_EXECUTE_READWRITE, &old)) {
            vtbl[s.first] = t.orig[s.first];
            VirtualProtect(&vtbl[s.first], sizeof(void*), old, &old);
        }
    }
    int count = kCopyMax;  // entries from the address point, up to the end of readable memory
    MEMORY_BASIC_INFORMATION mbi = {};
    if (VirtualQuery(vtbl, &mbi, sizeof(mbi))) {
        const uintptr_t endAddr = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
        const uintptr_t avail = (endAddr - reinterpret_cast<uintptr_t>(vtbl)) / sizeof(void*);
        if (avail < static_cast<uintptr_t>(count)) count = static_cast<int>(avail);
    }
    int need = 0;
    for (auto& s : slots) need = std::max(need, s.first + 1);
    if (count < need) {
        Log("%s not hooked: its table is too short to copy (%d of %d)", what, count, need);
        return;
    }
    void** copy = static_cast<void**>(VirtualAlloc(nullptr, (count + 2) * sizeof(void*), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!copy) {
        Log("%s not hooked: no memory for its table", what);
        return;
    }
    memcpy(copy, vtbl - 2, (count + 2) * sizeof(void*));
    void** mine = copy + 2;
    for (auto& s : slots) mine[s.first] = s.second;
    t.vtbl = mine;
    g_tableCount.store(n + 1, std::memory_order_release);
    InterlockedExchangePointer(reinterpret_cast<PVOID*>(obj), mine);
    const bool ok = *static_cast<void** volatile*>(obj) == mine;
    Log("hooked %s: own table %p (copy of %p, %d entries; class table not writable, %d of %zu writes stuck)%s", what,
        (void*)mine, (void*)vtbl, count, stuck, slots.size(), ok ? "" : " -- the object did NOT take it");
}

// vtable slots (mingw-w64 d3d11_1.h / dxgi1_2.h order)
enum {
    kPSSetShaderResources = 8, kPSSetShader = 9, kPSSetSamplers = 10, kVSSetShader = 11,
    kDrawIndexed = 12, kDraw = 13, kPSSetConstantBuffers = 16, kDrawIndexedInstanced = 20,
    kDrawInstanced = 21, kOMSetRenderTargets = 33, kOMSetRenderTargetsAndUAVs = 34, kRSSetViewports = 44,
    kExecuteCommandList = 58, kClearState = 110, kFinishCommandList = 114, kPSSetConstantBuffers1 = 123,
};
enum {
    kCreateVertexShader = 12, kCreatePixelShader = 15, kCreateSamplerState = 23, kCreateDeferredContext = 27,
    kCreateDeferredContext1 = 44,
};
enum { kPresent = 8, kPresent1 = 22, kCreateSwapChain = 10, kCreateSwapChainForHwnd = 15 };

// ---------------------------------------------------------------- shader ids

struct Decl {
    char cls;
    uint32_t lo, hi;
};
struct ShaderInfo {
    uint32_t id = 0;
    bool world = false;
    std::vector<Decl> decls;
};
std::mutex g_shaderMutex;
std::unordered_map<void*, uint32_t> g_shaderIds;             // shader object -> id
std::unordered_map<uint32_t, std::vector<Decl>> g_decls;     // id -> registers it declares
std::unordered_set<uint32_t> g_worldVs;

uint32_t Fnv(const void* data, size_t n) {
    const uint8_t* p = static_cast<const uint8_t*>(data);
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 16777619u;
    return h;
}

// (DigimonDLSS main.cpp ParseDecls)
std::vector<Decl> ParseDecls(const uint8_t* p, size_t n) {
    std::vector<Decl> out;
    auto u32 = [&](size_t off) -> uint32_t {
        uint32_t v = 0;
        if (off + 4 <= n) memcpy(&v, p + off, 4);
        return v;
    };
    if (n < 32 || memcmp(p, "DXBC", 4) != 0) return out;
    const uint32_t parts = u32(28);
    for (uint32_t i = 0; i < parts && 32 + i * 4 + 4 <= n; ++i) {
        const size_t part = u32(32 + i * 4);
        if (part + 8 > n || memcmp(p + part, "RDEF", 4) != 0) continue;
        const size_t data = part + 8, size = u32(part + 4);
        if (data + size > n) continue;
        const uint32_t count = u32(data + 8), off = u32(data + 12);
        const uint32_t version = u32(data + 16);
        const bool sm51 = ((version >> 8) & 0xff) == 5 && (version & 0xff) == 1;
        const uint32_t stride = sm51 ? 40 : 32;
        for (uint32_t k = 0; k < count; ++k) {
            const size_t at = data + off + k * stride;
            if (at + stride > data + size) break;
            const uint32_t type = u32(at + 4);
            const char cls = type == 0 ? 'b' : type == 3 ? 's' : (type == 4 || type >= 6) && type != 7 ? 'u' : 't';
            const uint32_t lo = u32(at + 20), cnt = u32(at + 24);
            out.push_back({cls, lo, cnt ? lo + cnt - 1 : lo});
        }
    }
    if (out.empty()) {
        const ShaderDecl d = ParseDxbc(p, n);
        if (d.valid) {
            for (uint32_t i = 0; i < 128; ++i)
                if (d.HasSrv(i)) out.push_back({'t', i, i});
            for (uint32_t i = 0; i < 64; ++i)
                if (d.HasUav(i)) out.push_back({'u', i, i});
            for (uint32_t i = 0; i < 14; ++i)
                if (d.HasCb(i)) out.push_back({'b', i, i});
            if (out.empty()) out.push_back({'-', 0, 0});
        }
    }
    return out;
}

// The TAA's constants as motion.hlsl reads them (byte offsets in cb0).
struct NeededVar {
    const char* name;
    uint32_t offset;
};
const NeededVar kTaaVars[] = {{"wCameraPosition", 16}, {"wCameraRightVector", 32}, {"wCameraUpVector", 48},
                              {"wCameraFrontVector", 64}, {"ColorTextureSize", 96}, {"TemporalAAParams", 112},
                              {"CorrectHistoryViewParams", 224}, {"PrevViewProj", 240}};
std::unordered_set<uint32_t> g_taaIds = {0x40e6b08fu};
int g_taaVariantsLogged = 0;

// Reads RDEF: the constant buffers' variables and the bound resources. True when cb0 holds the
// TAA's variables at the offsets motion.hlsl expects; `summary` lists what was found.
bool TaaLayout(const uint8_t* p, size_t n, std::string& summary) {
    auto u32 = [&](size_t off) -> uint32_t {
        uint32_t v = 0;
        if (off + 4 <= n) memcpy(&v, p + off, 4);
        return v;
    };
    auto str = [&](size_t off) -> std::string {
        std::string r;
        while (off < n && p[off] && r.size() < 64) r += static_cast<char>(p[off++]);
        return r;
    };
    if (n < 32 || memcmp(p, "DXBC", 4) != 0) return false;
    const uint32_t parts = u32(28);
    for (uint32_t i = 0; i < parts; ++i) {
        const size_t part = u32(32 + i * 4);
        if (part + 8 > n || memcmp(p + part, "RDEF", 4) != 0) continue;
        const size_t d = part + 8;
        const uint32_t cbCount = u32(d), cbOff = u32(d + 4), bindCount = u32(d + 8), bindOff = u32(d + 12);
        const bool sm5 = memcmp(p + std::min(n - 4, d + 28), "RD11", 4) == 0;
        const uint32_t varStride = sm5 ? 40 : 24, bindStride = sm5 ? 32 : 32;
        int matched = 0;
        for (uint32_t b = 0; b < bindCount && b < 32; ++b) {
            const size_t at = d + bindOff + b * bindStride;
            const uint32_t type = u32(at + 4), point = u32(at + 20);
            const char cls = type == 0 ? 'b' : type == 3 ? 's' : (type == 4 || type >= 6) && type != 7 ? 'u' : 't';
            summary += (b ? " " : "binds: ") + str(d + u32(at)) + "=" + cls + std::to_string(point);
        }
        for (uint32_t c = 0; c < cbCount && c < 8; ++c) {
            const size_t cb = d + cbOff + c * 24;
            const uint32_t varCount = u32(cb + 4), varOff = u32(cb + 8);
            summary += " | cb " + str(d + u32(cb)) + " (" + std::to_string(u32(cb + 12)) + " bytes):";
            for (uint32_t v = 0; v < varCount && v < 48; ++v) {
                const size_t at = d + varOff + v * varStride;
                const std::string name = str(d + u32(at));
                const uint32_t off = u32(at + 4);
                summary += " " + name + "@" + std::to_string(off);
                if (c == 0)
                    for (const NeededVar& nv : kTaaVars) {
                        const std::string want = nv.name;
                        // This build names them TemporalAAParams0..6 and TemporalAAPrevViewProj.
                        if (off == nv.offset && (name == want || name == want + "0" || name == "TemporalAA" + want)) ++matched;
                    }
            }
        }
        return matched == static_cast<int>(sizeof(kTaaVars) / sizeof(kTaaVars[0]));
    }
    return false;
}

bool IsTaa(uint32_t id);
std::unordered_map<uint32_t, std::string> g_binds;  // pixel shader -> its resource names (RDEF)
std::unordered_set<void*> g_taaLikeCs;
int g_csLogged = 0;

void RecordComputeShader(void* shader, const void* code, size_t size) {
    if (!shader || !code || size < 16) return;
    const std::string text(static_cast<const char*>(code), size);
    if (text.find("TemporalAA") == std::string::npos && text.find("History") == std::string::npos) return;
    std::string summary;
    TaaLayout(static_cast<const uint8_t*>(code), size, summary);
    {
        std::lock_guard<std::mutex> lock(g_shaderMutex);
        g_taaLikeCs.insert(shader);
    }
    if (g_csLogged++ < 16) Log("TAA-like COMPUTE shader cs%08x (%zu bytes): %s", Fnv(code, size), size, summary.c_str());
}

void RecordShader(void* shader, const void* code, size_t size, bool vertex) {
    if (!shader || !code || !size) return;
    const uint32_t id = Fnv(code, size);
    std::vector<Decl> decls = ParseDecls(static_cast<const uint8_t*>(code), size);
    bool world = false;
    if (vertex) {
        const std::string s(static_cast<const char*>(code), size);
        world = s.find("ViewProj") != std::string::npos;
    }
    if (id == 0x40e6b08fu || id == 0x5921bc7eu || id == 0xf2011a7bu)
        Log("game shader %08x created (%s)", id, id == 0x40e6b08fu ? "TAA" : id == 0x5921bc7eu ? "stretch" : "tonemap");
    if (!vertex && size > 16) {
        const std::string text(static_cast<const char*>(code), size);
        {
            std::string summary;
            TaaLayout(static_cast<const uint8_t*>(code), size, summary);
            const size_t bar = summary.find(" | ");
            std::lock_guard<std::mutex> lock(g_shaderMutex);
            g_binds[id] = summary.substr(0, std::min<size_t>(bar, 400));
        }
        if (text.find("TemporalAAParams") != std::string::npos) {
            std::string summary;
            const bool ok = TaaLayout(static_cast<const uint8_t*>(code), size, summary);
            {
                std::lock_guard<std::mutex> lock(g_shaderMutex);
                if (ok) g_taaIds.insert(id);
            }
            if (g_taaVariantsLogged++ < 24)
                Log("TAA-like shader ps%08x (%zu bytes): %s -- %s", id, size,
                    ok ? "constants match, used as the TAA" : "constants DIFFER, not used", summary.c_str());
        }
    }
    std::lock_guard<std::mutex> lock(g_shaderMutex);
    g_shaderIds[shader] = id;
    g_decls[id] = std::move(decls);
    if (world) g_worldVs.insert(id);
}

uint32_t ShaderId(void* shader) {
    if (!shader) return 0;
    std::lock_guard<std::mutex> lock(g_shaderMutex);
    auto it = g_shaderIds.find(shader);
    return it == g_shaderIds.end() ? 0 : it->second;
}

bool IsTaa(uint32_t id) {
    std::lock_guard<std::mutex> lock(g_shaderMutex);
    return g_taaIds.count(id) != 0;
}

bool IsWorldVs(uint32_t id) {
    std::lock_guard<std::mutex> lock(g_shaderMutex);
    return g_worldVs.count(id) != 0;
}

bool PsDeclaresSrv(uint32_t ps, uint32_t slot) {
    std::lock_guard<std::mutex> lock(g_shaderMutex);
    auto it = g_decls.find(ps);
    if (it == g_decls.end() || it->second.empty()) return true;
    for (const Decl& d : it->second)
        if (d.cls == 't' && slot >= d.lo && slot <= d.hi) return true;
    return false;
}

// ---------------------------------------------------------------- immediate context state
//
// Only the immediate context's bindings are needed (the TAA and the post chain run there);
// they're set and read on the thread that owns it.

struct Cb {
    ID3D11Buffer* buffer = nullptr;
    UINT first = 0;  // in 16-byte constants
    UINT num = 0;    // 0: the whole buffer
};
struct PassState {
    uint32_t ps = 0, vs = 0;
    ID3D11ShaderResourceView* psSrv[8] = {};
    Cb psCb0;
    ID3D11RenderTargetView* rtv0 = nullptr;
    ID3D11DepthStencilView* dsv = nullptr;
    D3D11_VIEWPORT vp = {};
};

ID3D11Device* g_device = nullptr;
ID3D11DeviceContext* g_imm = nullptr;
PassState g_state;  // the immediate context's

ID3D11Resource* ViewResource(ID3D11View* v) {
    if (!v) return nullptr;
    ID3D11Resource* r = nullptr;
    v->GetResource(&r);
    if (r) r->Release();  // the view keeps it alive while bound
    return r;
}

D3D11_TEXTURE2D_DESC DescOf(ID3D11Resource* r) {
    D3D11_TEXTURE2D_DESC d = {};
    ID3D11Texture2D* t = nullptr;
    if (r && SUCCEEDED(r->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t)))) {
        t->GetDesc(&d);
        t->Release();
    }
    return d;
}

// ---------------------------------------------------------------- render scale (engine's dynamic resolution)
// (DigimonDLSS main.cpp: found by code pattern, not by one build's addresses)

float* g_rateW = nullptr;
float* g_rateH = nullptr;
const uint8_t* g_forceFull = nullptr;
const uint8_t* g_perfMode = nullptr;
bool g_scaleOverride = false;
float g_scale = 1.0f;
bool g_flagSaved = false;
uint8_t g_flagOriginal = 0;

const uint8_t* Rel32(const uint8_t* at, int dispOffset, int insnEnd) {
    int32_t disp;
    memcpy(&disp, at + dispOffset, 4);
    return at + insnEnd + disp;
}

// ---- the game's own TAA pass (exe code) ---------------------------------------------------------
// TemporalAntiAliasEffectPass and BeginTemporalAAJitterEffectPass: their vtables in .rdata and the
// method that runs each pass (this exe: RVAs 0x1793138 -> 0x45b6f0, 0x1791030 -> 0x45a340).
typedef uint64_t (*PassRunFn)(void*, void*, void*, void*);
PassRunFn g_taaRun = nullptr, g_jitterRun = nullptr;
std::atomic<int> g_taaRunLogs{0};

bool ReturnTrue(void*) { return true; }
void* g_fakeVt[2 + 96];  // a copy of the parameters object's vtable with slot 6 answering yes
void** g_realVt = nullptr;

// Runs `run` with the parameters object's "TAA on?" (slot 6) answering yes, then puts it back.
uint64_t WithTaaOn(PassRunFn run, void* self, void* ctx, void* a3, void* a4, void* params) {
    void** real = *static_cast<void***>(params);
    if (real != g_realVt) {
        memcpy(g_fakeVt, real - 1, sizeof(void*) * 97);  // with the RTTI locator before slot 0
        g_fakeVt[1 + 6] = reinterpret_cast<void*>(ReturnTrue);
        g_realVt = real;
    }
    *static_cast<void***>(params) = g_fakeVt + 1;
    const uint64_t r = run(self, ctx, a3, a4);
    *static_cast<void***>(params) = real;
    return r;
}

// The check (exe+0x427720) is: TAA on = !(A && B) && T, three of the parameters object's values,
// read by hash through exe+0x41eb30 (a map at +0x90; a missing key gives a shared default at
// exe+0x1f66648). Each value object holds its flag in the byte at +0x10.
constexpr uint64_t kParamTaa = 0x7bf593ca6ad69f00ull, kParamOffA = 0x5d74bd824b25c698ull,
                   kParamOffB = 0xc7dde9027fc289c5ull;
typedef void** (*ParamLookupFn)(void*, uint64_t);

uint8_t* ParamFlag(void* params, uint64_t hash) {
    auto* base = reinterpret_cast<uint8_t*>(GetModuleHandleW(nullptr));
    void** slot = reinterpret_cast<ParamLookupFn>(base + 0x41eb30)(params, hash);
    if (!slot || reinterpret_cast<uint8_t*>(slot) == base + 0x1f66648 || !*slot) return nullptr;
    return static_cast<uint8_t*>(*slot) + 0x10;
}

// Turns the game's own TAA on (so its camera jitter and everything else follow), and logs it.
void FixTaaParams(void* params) {
    if (!params || !g_cfg.forceGameTaa) return;
    uint8_t* t = ParamFlag(params, kParamTaa);
    uint8_t* a = ParamFlag(params, kParamOffA);
    uint8_t* b = ParamFlag(params, kParamOffB);
    static int logs = 0;
    const int tv = t ? *t : -1, av = a ? *a : -1, bv = b ? *b : -1;
    const bool fixT = t && !*t, fixB = a && *a && b && *b;
    if ((fixT || fixB || logs == 0) && logs < 6) {
        ++logs;
        Log("game TAA values: TAA %d, off-switch A %d, B %d%s%s", tv, av, bv, fixT ? " -- TAA set to 1" : "",
            fixB ? " -- B set to 0" : "");
    }
    if (fixT) *t = 1;
    if (fixB) *b = 0;
}

uint64_t TaaPassRun(void* self, void* ctx, void* a3, void* a4) {
    Count(C_TaaPassRun);
    if (ctx) FixTaaParams(*reinterpret_cast<void**>(static_cast<uint8_t*>(ctx) + 0x60));
    // The pass first asks its parameters object (ctx+0x60), virtual +0x30, whether to run.
    bool on = false;
    void* params = ctx ? *reinterpret_cast<void**>(static_cast<uint8_t*>(ctx) + 0x60) : nullptr;
    if (params) {
        auto fn = (*reinterpret_cast<bool (***)(void*)>(params))[6];
        on = fn(params);
    }
    if (on) Count(C_TaaPassOn);
    if (g_taaRunLogs++ < 4) {
        const auto* base = reinterpret_cast<const uint8_t*>(GetModuleHandleW(nullptr));
        void** vt = params ? *static_cast<void***>(params) : nullptr;
        Log("game TAA pass called: parameters %p say %s (their vtable exe+0x%llx, check exe+0x%llx, jitter exe+0x%llx)%s",
            params, on ? "run" : "SKIP", vt ? static_cast<unsigned long long>(reinterpret_cast<const uint8_t*>(vt) - base) : 0ull,
            vt ? static_cast<unsigned long long>(static_cast<const uint8_t*>(vt[6]) - base) : 0ull,
            vt ? static_cast<unsigned long long>(static_cast<const uint8_t*>(vt[7]) - base) : 0ull,
            !on && params && g_cfg.forceGameTaa ? " -- running it anyway (ForceGameTaa=1)" : "");
    }
    if (!on && params && g_cfg.forceGameTaa) return WithTaaOn(g_taaRun, self, ctx, a3, a4, params);
    return g_taaRun(self, ctx, a3, a4);
}
uint64_t JitterPassRun(void* self, void* ctx, void* a3, void* a4) {
    Count(C_JitterPassRun);
    void* params = ctx ? *reinterpret_cast<void**>(static_cast<uint8_t*>(ctx) + 0x60) : nullptr;
    FixTaaParams(params);
    if (params && g_cfg.forceGameTaa) return WithTaaOn(g_jitterRun, self, ctx, a3, a4, params);
    return g_jitterRun(self, ctx, a3, a4);
}

void HookPassSlot(uint8_t* base, uint32_t slotRva, uint32_t fnRva, void* mine, PassRunFn* orig, const char* what) {
    void** slot = reinterpret_cast<void**>(base + slotRva);
    if (*slot != base + fnRva) {
        Log("%s: not this exe build (slot holds exe+0x%llx), left alone", what,
            static_cast<unsigned long long>(static_cast<uint8_t*>(*slot) - base));
        return;
    }
    *orig = reinterpret_cast<PassRunFn>(*slot);
    DWORD old;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) {
        Log("%s: VirtualProtect failed (%lu)", what, GetLastError());
        return;
    }
    *slot = mine;
    VirtualProtect(slot, sizeof(void*), old, &old);
    Log("%s: watched (%s)", what, *slot == mine ? "ok" : "write lost");
}

void HookGamePasses() {
    auto* base = reinterpret_cast<uint8_t*>(GetModuleHandleW(nullptr));
    HookPassSlot(base, 0x1793138, 0x45b6f0, (void*)TaaPassRun, &g_taaRun, "game TAA pass");
    HookPassSlot(base, 0x1791030, 0x45a340, (void*)JitterPassRun, &g_jitterRun, "game jitter pass");
}

void FindRenderScale() {
    const auto* base = reinterpret_cast<const uint8_t*>(GetModuleHandleW(nullptr));
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++sec) {
        if (memcmp(sec->Name, ".text", 5) != 0) continue;
        const uint8_t* p = base + sec->VirtualAddress;
        const size_t n = sec->Misc.VirtualSize;
        int found = 0;
        for (size_t k = 0; k + 56 <= n; ++k) {
            const uint8_t* q = p + k;
            if (q[0] != 0x0F || q[1] != 0xB6 || q[2] != 0x05 || q[7] != 0x90 || q[8] != 0x84 || q[9] != 0xC0 ||
                q[10] != 0x74 || q[12] != 0xF3 || q[13] != 0x0F || q[14] != 0x10 || q[15] != 0x0D || q[33] != 0x80 ||
                q[34] != 0x3D || q[39] != 0x00 || q[40] != 0xF3 || q[41] != 0x0F || q[42] != 0x10 || q[43] != 0x15 ||
                q[48] != 0xF3 || q[49] != 0x0F || q[50] != 0x10 || (q[51] != 0x0D && q[51] != 0x1D))
                continue;
            ++found;
            if (g_rateW) continue;
            g_forceFull = Rel32(q, 3, 7);
            g_perfMode = Rel32(q, 35, 40);
            g_rateW = const_cast<float*>(reinterpret_cast<const float*>(Rel32(q, 44, 48)));
            g_rateH = const_cast<float*>(reinterpret_cast<const float*>(Rel32(q, 52, 56)));
            Log("render scale code at exe+0x%llx: rate %.3f x %.3f, force-full flag %u, FPSPerformanceMode %u",
                static_cast<unsigned long long>(q - base), *g_rateW, *g_rateH, *g_forceFull, *g_perfMode);
        }
        Log("render scale pattern: %d match(es)%s", found, found ? "" : " -- upscaling unavailable, Native AA still works");
        return;
    }
}

void ApplyRenderScale() {
    if (!g_rateW) return;
    auto* flag = const_cast<uint8_t*>(g_forceFull);
    if (!g_scaleOverride) {
        if (g_flagSaved) {
            *flag = g_flagOriginal;
            *g_rateW = 1.0f;
            *g_rateH = 1.0f;
            g_flagSaved = false;
            Log("render scale back to 100%%");
        }
        return;
    }
    if (!g_flagSaved) {
        g_flagOriginal = *flag;
        g_flagSaved = true;
        Log("render scale %.2f (force-full flag was %u)", g_scale, g_flagOriginal);
    }
    *flag = 0;
    *g_rateW = g_scale;
    *g_rateH = g_scale;
}

bool SetRenderScale(float scale) {
    g_scale = scale;
    g_scaleOverride = scale < 0.999f;
    return g_rateW != nullptr;
}

// ---------------------------------------------------------------- GPU objects

struct Tex {
    ID3D11Texture2D* tex = nullptr;
    ID3D11UnorderedAccessView* uav = nullptr;
    ID3D11ShaderResourceView* srv = nullptr;
    UINT w = 0, h = 0;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    void Release() {
        SafeRelease(srv), SafeRelease(uav), SafeRelease(tex);
        w = h = 0;
        format = DXGI_FORMAT_UNKNOWN;
    }
};

struct Gpu {
    ID3D11Device* device = nullptr;
    ID3DDeviceContextState* state = nullptr;
    ID3D11ComputeShader* motionCs = nullptr;
    ID3D11ComputeShader* copyCs = nullptr;
    ID3D11ComputeShader* rcasCs = nullptr;
    ID3D11Buffer* params = nullptr;
    ID3D11Buffer* sizeCb = nullptr;
    Tex motion, depth, mask, revDepth;  // revDepth: near / linear depth (reversed, 0..1) for MetalFX
    Tex hdrIn, hdrMfx, hdrOut;          // native AA: rgba16f copies around MetalFX, then the TAA's format
    Tex ldrIn, ldrOut, sharpened;       // upscaling: the tonemapped image, MetalFX's output, RCAS
    bool mfxChecked = false, mfxOk = false;
} g_gpu;

constexpr float kNear = 0.01f;

void ReleaseTextures() {
    for (Tex* t : {&g_gpu.motion, &g_gpu.depth, &g_gpu.mask, &g_gpu.revDepth, &g_gpu.hdrIn, &g_gpu.hdrMfx,
                   &g_gpu.hdrOut, &g_gpu.ldrIn, &g_gpu.ldrOut, &g_gpu.sharpened})
        t->Release();
}

bool InitGpu(ID3D11Device* device, std::string& error) {
    if (g_gpu.device == device && g_gpu.state) return true;
    ReleaseTextures();
    g_gpu.device = device;
    ID3D11Device1* dev1 = nullptr;
    if (FAILED(device->QueryInterface(__uuidof(ID3D11Device1), reinterpret_cast<void**>(&dev1)))) {
        error = "Direct3D 11.1 not available";
        return false;
    }
    const D3D_FEATURE_LEVEL level = device->GetFeatureLevel();
    dev1->CreateDeviceContextState(0, &level, 1, D3D11_SDK_VERSION, __uuidof(ID3D11Device), nullptr, &g_gpu.state);
    dev1->Release();
    if (!g_gpu.state) {
        error = "couldn't create a device context state";
        return false;
    }
    if (FAILED(device->CreateComputeShader(kMotionCs, sizeof(kMotionCs), nullptr, &g_gpu.motionCs)) ||
        FAILED(device->CreateComputeShader(kCopyCs, sizeof(kCopyCs), nullptr, &g_gpu.copyCs)) ||
        FAILED(device->CreateComputeShader(kRcasCs, sizeof(kRcasCs), nullptr, &g_gpu.rcasCs))) {
        error = "couldn't create the compute shaders";
        return false;
    }
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = 256;
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    if (FAILED(device->CreateBuffer(&bd, nullptr, &g_gpu.params)) || FAILED(device->CreateBuffer(&bd, nullptr, &g_gpu.sizeCb))) {
        error = "couldn't create a constant buffer";
        return false;
    }
    Log("GPU objects ready");
    return true;
}

DXGI_FORMAT Typed(DXGI_FORMAT f) {
    switch (f) {
        case DXGI_FORMAT_R8G8B8A8_TYPELESS: return DXGI_FORMAT_R8G8B8A8_UNORM;
        case DXGI_FORMAT_B8G8R8A8_TYPELESS: return DXGI_FORMAT_B8G8R8A8_UNORM;
        case DXGI_FORMAT_R10G10B10A2_TYPELESS: return DXGI_FORMAT_R10G10B10A2_UNORM;
        case DXGI_FORMAT_R16G16B16A16_TYPELESS: return DXGI_FORMAT_R16G16B16A16_FLOAT;
        default: return f;
    }
}

bool Ensure(Tex& t, UINT w, UINT h, DXGI_FORMAT f, bool uav, bool srv, std::string& error, const char* what) {
    if (t.tex && t.w == w && t.h == h && t.format == f) return true;
    t.Release();
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = w, d.Height = h, d.MipLevels = 1, d.ArraySize = 1, d.Format = f;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    if (FAILED(g_gpu.device->CreateTexture2D(&d, nullptr, &t.tex)) ||
        (uav && FAILED(g_gpu.device->CreateUnorderedAccessView(t.tex, nullptr, &t.uav))) ||
        (srv && FAILED(g_gpu.device->CreateShaderResourceView(t.tex, nullptr, &t.srv)))) {
        t.Release();
        error = std::string("couldn't create the ") + what + " texture";
        return false;
    }
    t.w = w, t.h = h, t.format = f;
    Log("texture %s: %ux%u format %u", what, w, h, static_cast<unsigned>(f));
    return true;
}

// Runs `cs` on a clean pipeline state (the game's bindings stay as they are).
struct CleanState {
    ID3D11DeviceContext1* ctx1 = nullptr;
    ID3DDeviceContextState* gameState = nullptr;
    explicit CleanState(ID3D11DeviceContext* context) {
        context->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&ctx1));
        ctx1->SwapDeviceContextState(g_gpu.state, &gameState);
        ctx1->ClearState();
    }
    ~CleanState() {
        ctx1->ClearState();
        ctx1->SwapDeviceContextState(gameState, nullptr);
        if (gameState) gameState->Release();
        ctx1->Release();
    }
};

// src (any float4-readable view) -> dst UAV, w x h at the top left.
void Copy(ID3D11DeviceContext* context, ID3D11ShaderResourceView* src, ID3D11UnorderedAccessView* dst, UINT w, UINT h) {
    CleanState s(context);
    const uint32_t size[4] = {w, h, 0, 0};
    s.ctx1->UpdateSubresource(g_gpu.sizeCb, 0, nullptr, size, 0, 0);
    s.ctx1->CSSetConstantBuffers(0, 1, &g_gpu.sizeCb);
    s.ctx1->CSSetShaderResources(0, 1, &src);
    s.ctx1->CSSetUnorderedAccessViews(0, 1, &dst, nullptr);
    s.ctx1->CSSetShader(g_gpu.copyCs, nullptr, 0);
    s.ctx1->Dispatch((w + 7) / 8, (h + 7) / 8, 1);
}

// ---------------------------------------------------------------- jitter

float Halton(int index, int base) {
    float f = 1, r = 0;
    for (int i = index; i > 0; i /= base) {
        f /= base;
        r += f * (i % base);
    }
    return r;
}

int g_jitterPhases = 32;

void SampleOffset(int i, float* x, float* y) {
    const int k = (i % g_jitterPhases) + 1;
    *x = Halton(k, 2) - 0.5f;
    *y = Halton(k, 3) - 0.5f;
}

std::mutex g_mutex;  // everything below
int g_recordIndex = 0;
std::unordered_map<void*, int> g_ctxIndex;   // deferred context -> jitter index it records with
std::unordered_map<void*, int> g_listIndex;  // finished command list -> its index
std::map<int, int> g_frameIndices;           // indices of the lists executed since the last TAA
bool g_jitterLive = false;
float g_renderW = 0, g_renderH = 0;
std::map<std::pair<int, int>, bool> g_nearSizes;

bool RenderSized(const D3D11_VIEWPORT& v) {
    if (v.TopLeftX != 0 || v.TopLeftY != 0 || g_renderW <= 0 || g_renderH <= 0) return false;
    const float dw = std::fabs(v.Width - g_renderW), dh = std::fabs(v.Height - g_renderH);
    if (dw > 2.0f || dh > 2.0f) return false;
    if ((dw != 0 || dh != 0) && g_nearSizes.size() < 16 &&
        g_nearSizes.emplace(std::make_pair(static_cast<int>(v.Width * 100), static_cast<int>(v.Height * 100)), true).second)
        Log("viewport %gx%g matched to the render size %gx%g", v.Width, v.Height, g_renderW, g_renderH);
    return true;
}

struct Pending {
    bool set = false;
    UINT renderW = 0, renderH = 0;
    float jitterX = 0, jitterY = 0;
    int index = -1, lists = 0;
} g_pending;

bool g_beforeTaa = false;
bool g_immJittered = false;
std::unordered_set<uint64_t> g_immPairsLogged;
bool g_nativeFrame = false;
std::string g_error;
bool g_upscaleBroken = false;
uint64_t g_frames = 0, g_upscaledFrames = 0, g_fallbacks = 0, g_mixedFrames = 0, g_unjittered = 0, g_lastLogged = 0;
bool g_reset = true;
UINT g_lastRenderW = 0, g_lastOutW = 0, g_lastOutH = 0;
std::atomic<float> g_mipBias{0};
std::atomic<uint64_t> g_samplersSwapped{0};

// Motion vectors, depth and mask from what the TAA reads (DigimonDLSS BuildInputs).
void BuildInputs(ID3D11DeviceContext* context, const PassState& ps, UINT renderW, UINT renderH, float sx, float sy) {
    CleanState s(context);
    struct {
        float renderW, renderH, jitterX, jitterY;
        uint32_t mask;
        float near_;
        uint32_t pad[2];
    } p = {static_cast<float>(renderW), static_cast<float>(renderH), sx, sy, g_cfg.biasMask ? 1u : 0u, kNear, {}};
    s.ctx1->UpdateSubresource(g_gpu.params, 0, nullptr, &p, 0, 0);
    UINT num = ps.psCb0.num ? ps.psCb0.num : 32;
    num = (num + 15) & ~15u;
    ID3D11Buffer* cbs[2] = {ps.psCb0.buffer, g_gpu.params};
    const UINT firsts[2] = {ps.psCb0.first, 0}, nums[2] = {num, 16};
    s.ctx1->CSSetConstantBuffers1(0, 2, cbs, firsts, nums);
    ID3D11ShaderResourceView* srvs[2] = {ps.psSrv[1], ps.psSrv[4]};
    s.ctx1->CSSetShaderResources(0, 2, srvs);
    ID3D11UnorderedAccessView* uavs[4] = {g_gpu.motion.uav, g_gpu.depth.uav, g_gpu.mask.uav, g_gpu.revDepth.uav};
    s.ctx1->CSSetUnorderedAccessViews(0, 4, uavs, nullptr);
    s.ctx1->CSSetShader(g_gpu.motionCs, nullptr, 0);
    s.ctx1->Dispatch((renderW + 7) / 8, (renderH + 7) / 8, 1);
}

// MetalFX Temporal through DXMT: color (render area at the top left) -> out (outW x outH).
bool MetalFX(ID3D11DeviceContext* context, ID3D11Resource* color, UINT renderW, UINT renderH, float sx, float sy,
             ID3D11Resource* out, std::string& error) {
    IMTLD3D11ContextExt1* ext = nullptr;
    if (FAILED(context->QueryInterface(IID_MTLContextExt1, reinterpret_cast<void**>(&ext))) || !ext) {
        error = "DXMT's MetalFX interface is missing (not DXMT?)";
        return false;
    }
    if (!g_gpu.mfxChecked) {
        BOOL ok = FALSE;
        g_gpu.mfxChecked = true;
        g_gpu.mfxOk = SUCCEEDED(ext->CheckFeatureSupport(0, &ok, sizeof(ok))) && ok;
        Log("MetalFX Temporal: %s", g_gpu.mfxOk ? "supported" : "NOT supported on this device");
    }
    if (!g_gpu.mfxOk) {
        ext->Release();
        error = "MetalFX Temporal not supported";
        return false;
    }
    MTL_TEMPORAL_UPSCALE_D3D11_DESC d = {};
    d.InputContentWidth = renderW;
    d.InputContentHeight = renderH;
    d.AutoExposure = TRUE;
    d.InReset = g_reset;
    d.DepthReversed = TRUE;  // revDepth: near / linear depth
    d.MotionVectorInDisplayRes = FALSE;
    d.Color = color;
    d.Depth = g_gpu.revDepth.tex;
    d.MotionVector = g_gpu.motion.tex;
    d.Output = out;
    d.MotionVectorScaleX = 1.0f;
    d.MotionVectorScaleY = 1.0f;
    d.PreExposure = 1.0f;
    // The shift applied to the image (DLSS's convention, as DXMT's nvngx passes it on).
    d.JitterOffsetX = g_cfg.flipX ? sx : -sx;
    d.JitterOffsetY = g_cfg.flipY ? sy : -sy;
    t_busy = true;
    ext->TemporalUpscale(&d);
    t_busy = false;
    ext->Release();
    return true;
}

ID3D11Texture2D* Sharpened(ID3D11DeviceContext* context, Tex& out, UINT w, UINT h) {
    if (g_cfg.sharpness <= 0.001f) return out.tex;
    std::string error;
    if (!Ensure(g_gpu.sharpened, out.w, out.h, out.format, true, false, error, "sharpening output")) return out.tex;
    if (!out.srv && FAILED(g_gpu.device->CreateShaderResourceView(out.tex, nullptr, &out.srv))) return out.tex;
    CleanState s(context);
    struct {
        float sharpness, pad[3];
        uint32_t w, h, pad2[2];
    } p = {g_cfg.sharpness, {}, w, h, {}};
    s.ctx1->UpdateSubresource(g_gpu.sizeCb, 0, nullptr, &p, 0, 0);
    s.ctx1->CSSetConstantBuffers(0, 1, &g_gpu.sizeCb);
    s.ctx1->CSSetShaderResources(0, 1, &out.srv);
    s.ctx1->CSSetUnorderedAccessViews(0, 1, &g_gpu.sharpened.uav, nullptr);
    s.ctx1->CSSetShader(g_gpu.rcasCs, nullptr, 0);
    s.ctx1->Dispatch((w + 7) / 8, (h + 7) / 8, 1);
    return g_gpu.sharpened.tex;
}

bool FallBack(const std::string& why) {
    g_jitterLive = false;
    g_pending.set = false;
    ++g_fallbacks;
    g_reset = true;
    if (why != g_error) Log("game TAA used: %s", why.c_str());
    g_error = why;
    return false;
}

void Succeeded(UINT renderW, UINT outW, UINT outH, int index, int lists) {
    g_jitterLive = true;
    g_reset = false;
    g_error.clear();
    ++g_frames;
    if (renderW != g_lastRenderW || outW != g_lastOutW || outH != g_lastOutH || g_frames - g_lastLogged >= 3600) {
        g_lastLogged = g_frames;
        g_lastRenderW = renderW, g_lastOutW = outW, g_lastOutH = outH;
        Log("MetalFX frame %llu: render width %u -> %ux%u, jitter index %d (of %d) from %d command lists, "
            "mixed-jitter frames %llu, unjittered %llu",
            static_cast<unsigned long long>(g_frames), renderW, outW, outH, index, g_jitterPhases, lists,
            static_cast<unsigned long long>(g_mixedFrames), static_cast<unsigned long long>(g_unjittered));
    }
}

constexpr uint32_t kTaaPs = 0x40e6b08f;
constexpr uint32_t kBlitPs = 0x5921bc7e;
constexpr uint32_t kTonemapPs = 0xf2011a7b;

// The TAA draw. True: skipped (MetalFX ran, or the colour was passed on for the stretch).
bool g_taaSeen = false;
bool g_presentLive = false;

bool OnTaa(ID3D11DeviceContext* context, const PassState& ps) {
    Count(C_Taa);
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_taaSeen) {
        g_taaSeen = true;
        Log("first TAA pass: viewport %gx%g, colour %s, depth %s, flags %s, cb0 %s", ps.vp.Width, ps.vp.Height,
            ps.psSrv[0] ? "yes" : "NO", ps.psSrv[1] ? "yes" : "NO", ps.psSrv[4] ? "yes" : "NO", ps.psCb0.buffer ? "yes" : "NO");
    }
    int index = -1, lists = 0, best = 0;
    for (const auto& [i, n] : g_frameIndices) {
        lists += n;
        if (n > best) best = n, index = i;
    }
    if (g_frameIndices.size() > 1) ++g_mixedFrames;
    g_frameIndices.clear();
    g_renderW = ps.vp.Width, g_renderH = ps.vp.Height;
    g_pending.set = false;
    g_beforeTaa = false;
    g_nativeFrame = false;

    if (!g_cfg.enabled) {
        g_jitterLive = false;
        g_reset = true;
        g_error.clear();
        return false;
    }
    ID3D11Resource* color = ViewResource(ps.psSrv[0]);
    ID3D11Resource* target = ViewResource(ps.rtv0);
    if (!color || !target || !ps.psSrv[1] || !ps.psSrv[4] || !ps.psCb0.buffer) return FallBack("TAA inputs not all bound");
    const UINT renderW = static_cast<UINT>(ps.vp.Width), renderH = static_cast<UINT>(ps.vp.Height);
    if (!renderW || !renderH) return FallBack("no TAA viewport");
    const D3D11_TEXTURE2D_DESC cd = DescOf(color), td = DescOf(target);
    if (!cd.Width || cd.Width < renderW || cd.Height < renderH || !td.Width) return FallBack("unexpected TAA textures");
    const bool upscaling = renderW < td.Width || renderH < td.Height;

    float sx = 0, sy = 0;
    if (g_cfg.jitter && index >= 0) SampleOffset(index, &sx, &sy);
    else if (g_cfg.jitter) ++g_unjittered;

    t_busy = true;
    std::string error;
    bool ok = InitGpu(g_device, error) &&
              Ensure(g_gpu.motion, cd.Width, cd.Height, DXGI_FORMAT_R16G16_FLOAT, true, false, error, "motion") &&
              Ensure(g_gpu.revDepth, cd.Width, cd.Height, DXGI_FORMAT_R32_FLOAT, true, false, error, "depth (reversed)") &&
              Ensure(g_gpu.depth, cd.Width, cd.Height, DXGI_FORMAT_R32_FLOAT, true, false, error, "depth") &&
              Ensure(g_gpu.mask, cd.Width, cd.Height, DXGI_FORMAT_R8_UNORM, true, false, error, "mask");
    if (ok) BuildInputs(context, ps, renderW, renderH, sx, sy);
    const D3D11_BOX box = {0, 0, 0, renderW, renderH, 1};
    if (ok && upscaling) {
        // The post chain gets this frame's colour as it is; MetalFX runs at the stretch.
        context->CopySubresourceRegion(target, 0, 0, 0, 0, color, 0, &box);
        g_pending = {true, renderW, renderH, sx, sy, index, lists};
    } else if (ok) {
        // Native AA: the HDR colour (r11g11b10f) goes through rgba16f copies around MetalFX.
        ID3D11ShaderResourceView* colorSrv = ps.psSrv[0];
        ok = Ensure(g_gpu.hdrIn, cd.Width, cd.Height, DXGI_FORMAT_R16G16B16A16_FLOAT, true, false, error, "native AA input") &&
             Ensure(g_gpu.hdrMfx, td.Width, td.Height, DXGI_FORMAT_R16G16B16A16_FLOAT, true, true, error, "native AA MetalFX") &&
             Ensure(g_gpu.hdrOut, td.Width, td.Height, Typed(td.Format), true, false, error, "native AA output");
        if (ok) {
            Copy(context, colorSrv, g_gpu.hdrIn.uav, renderW, renderH);
            ok = MetalFX(context, g_gpu.hdrIn.tex, renderW, renderH, sx, sy, g_gpu.hdrMfx.tex, error);
        }
        if (ok) {
            Copy(context, g_gpu.hdrMfx.srv, g_gpu.hdrOut.uav, renderW, renderH);
            context->CopySubresourceRegion(target, 0, 0, 0, 0, g_gpu.hdrOut.tex, 0, &box);
        }
        g_nativeFrame = ok;
    }
    t_busy = false;
    if (!ok) return FallBack(error.empty() ? "MetalFX failed" : error);
    if (!upscaling) Succeeded(renderW, renderW, renderH, index, lists);
    return true;
}

// The stretch to output size (ps5921bc7e after a pending TAA frame): MetalFX on the tonemapped image.
bool OnStretch(ID3D11DeviceContext* context, const PassState& ps) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_pending.set) return false;
    const UINT outW = static_cast<UINT>(ps.vp.Width), outH = static_cast<UINT>(ps.vp.Height);
    if (ps.vp.TopLeftX != 0 || ps.vp.TopLeftY != 0 || outW <= g_pending.renderW || outH <= g_pending.renderH) return false;
    ID3D11Resource* src = ViewResource(ps.psSrv[0]);
    ID3D11Resource* target = ViewResource(ps.rtv0);
    if (!src || !target) return false;
    const D3D11_TEXTURE2D_DESC sd = DescOf(src), td = DescOf(target);
    if (sd.Width < g_pending.renderW || sd.Height < g_pending.renderH || td.Width < outW || td.Height < outH) return false;
    if (Typed(sd.Format) != DXGI_FORMAT_R8G8B8A8_UNORM && Typed(sd.Format) != DXGI_FORMAT_B8G8R8A8_UNORM) return false;
    const Pending p = g_pending;
    g_pending.set = false;

    t_busy = true;
    std::string error;
    bool ok = Ensure(g_gpu.ldrIn, sd.Width, sd.Height, Typed(sd.Format), false, false, error, "upscaling input") &&
              Ensure(g_gpu.ldrOut, td.Width, td.Height, Typed(td.Format), true, false, error, "upscaling output");
    if (ok) {
        const D3D11_BOX in = {0, 0, 0, p.renderW, p.renderH, 1};
        context->CopySubresourceRegion(g_gpu.ldrIn.tex, 0, 0, 0, 0, src, 0, &in);
        ok = MetalFX(context, g_gpu.ldrIn.tex, p.renderW, p.renderH, p.jitterX, p.jitterY, g_gpu.ldrOut.tex, error);
        if (ok) {
            const D3D11_BOX out = {0, 0, 0, outW, outH, 1};
            context->CopySubresourceRegion(target, 0, 0, 0, 0, Sharpened(context, g_gpu.ldrOut, outW, outH), 0, &out);
        }
    }
    t_busy = false;
    if (!ok) {
        g_upscaleBroken = true;
        FallBack("upscaling failed: " + (error.empty() ? std::string("MetalFX failed") : error) + " (back to 100%)");
        return false;
    }
    ++g_upscaledFrames;
    Succeeded(p.renderW, outW, outH, p.index, p.lists);
    return true;
}

// ---------------------------------------------------------------- samplers (texture detail)

std::mutex g_samplerMutex;
std::unordered_map<ID3D11SamplerState*, D3D11_SAMPLER_DESC> g_materialSamplers;
std::unordered_map<ID3D11SamplerState*, ID3D11SamplerState*> g_biased;
float g_biasMade = 0;

bool IsMaterialSampler(const D3D11_SAMPLER_DESC& d) {
    const bool aniso = d.Filter == D3D11_FILTER_ANISOTROPIC;
    const bool trilinear = d.Filter == D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    return (aniso || trilinear) && d.AddressU == D3D11_TEXTURE_ADDRESS_WRAP && d.MaxLOD > d.MinLOD;
}

typedef HRESULT(STDMETHODCALLTYPE* CreateSamplerFn)(ID3D11Device*, const D3D11_SAMPLER_DESC*, ID3D11SamplerState**);

// ---------------------------------------------------------------- the hooks: context

typedef void(STDMETHODCALLTYPE* SetSrvFn)(ID3D11DeviceContext*, UINT, UINT, ID3D11ShaderResourceView* const*);
typedef void(STDMETHODCALLTYPE* SetPsFn)(ID3D11DeviceContext*, ID3D11PixelShader*, ID3D11ClassInstance* const*, UINT);
typedef void(STDMETHODCALLTYPE* SetVsFn)(ID3D11DeviceContext*, ID3D11VertexShader*, ID3D11ClassInstance* const*, UINT);
typedef void(STDMETHODCALLTYPE* SetSamplersFn)(ID3D11DeviceContext*, UINT, UINT, ID3D11SamplerState* const*);
typedef void(STDMETHODCALLTYPE* DrawIndexedFn)(ID3D11DeviceContext*, UINT, UINT, INT);
typedef void(STDMETHODCALLTYPE* DrawFn)(ID3D11DeviceContext*, UINT, UINT);
typedef void(STDMETHODCALLTYPE* DrawIndexedInstancedFn)(ID3D11DeviceContext*, UINT, UINT, UINT, INT, UINT);
typedef void(STDMETHODCALLTYPE* DrawInstancedFn)(ID3D11DeviceContext*, UINT, UINT, UINT, UINT);
typedef void(STDMETHODCALLTYPE* SetCbFn)(ID3D11DeviceContext*, UINT, UINT, ID3D11Buffer* const*);
typedef void(STDMETHODCALLTYPE* SetCb1Fn)(ID3D11DeviceContext1*, UINT, UINT, ID3D11Buffer* const*, const UINT*, const UINT*);
typedef void(STDMETHODCALLTYPE* OMSetRTFn)(ID3D11DeviceContext*, UINT, ID3D11RenderTargetView* const*, ID3D11DepthStencilView*);
typedef void(STDMETHODCALLTYPE* OMSetRTUavFn)(ID3D11DeviceContext*, UINT, ID3D11RenderTargetView* const*,
                                              ID3D11DepthStencilView*, UINT, UINT, ID3D11UnorderedAccessView* const*,
                                              const UINT*);
typedef void(STDMETHODCALLTYPE* SetVpFn)(ID3D11DeviceContext*, UINT, const D3D11_VIEWPORT*);
typedef void(STDMETHODCALLTYPE* ExecFn)(ID3D11DeviceContext*, ID3D11CommandList*, BOOL);
typedef void(STDMETHODCALLTYPE* ClearFn)(ID3D11DeviceContext*);
typedef HRESULT(STDMETHODCALLTYPE* FinishFn)(ID3D11DeviceContext*, BOOL, ID3D11CommandList**);

bool IsImm(ID3D11DeviceContext* c) { return c == g_imm; }

void STDMETHODCALLTYPE H_PSSetShaderResources(ID3D11DeviceContext* c, UINT start, UINT n, ID3D11ShaderResourceView* const* v) {
    if (IsImm(c) && !t_busy && v)
        for (UINT i = 0; i < n; ++i)
            if (start + i < 8) g_state.psSrv[start + i] = v[i];
    Orig<SetSrvFn>(c, kPSSetShaderResources)(c, start, n, v);
}

void STDMETHODCALLTYPE H_PSSetShader(ID3D11DeviceContext* c, ID3D11PixelShader* s, ID3D11ClassInstance* const* ci, UINT n) {
    if (!t_busy) {
        const uint32_t id = ShaderId(s);
        if (id && IsTaa(id)) Count(IsImm(c) ? C_TaaBindImm : C_TaaBindDef);
        if (id) {
            std::string binds;
            bool fresh = false;
            {
                std::lock_guard<std::mutex> lock(g_shaderMutex);
                static std::unordered_set<uint32_t> logged;
                auto it = g_binds.find(id);
                if (it != g_binds.end() && it->second.find("History") != std::string::npos && logged.size() < 32 &&
                    logged.insert(id).second)
                    fresh = true, binds = it->second;
            }
            if (fresh) Log("pixel shader with a history input set on the %s context: ps%08x; %s", IsImm(c) ? "main" : "deferred", id, binds.c_str());
        }
        if (IsImm(c)) g_state.ps = id;
    }
    Orig<SetPsFn>(c, kPSSetShader)(c, s, ci, n);
}

void STDMETHODCALLTYPE H_VSSetShader(ID3D11DeviceContext* c, ID3D11VertexShader* s, ID3D11ClassInstance* const* ci, UINT n) {
    if (IsImm(c) && !t_busy) g_state.vs = ShaderId(s);
    Orig<SetVsFn>(c, kVSSetShader)(c, s, ci, n);
}

void STDMETHODCALLTYPE H_PSSetSamplers(ID3D11DeviceContext* c, UINT start, UINT n, ID3D11SamplerState* const* s) {
    const float bias = g_mipBias.load();
    if (t_busy || bias == 0 || !s || !n || n > 16) {
        Orig<SetSamplersFn>(c, kPSSetSamplers)(c, start, n, s);
        return;
    }
    ID3D11SamplerState* repl[16];
    bool any = false;
    {
        std::lock_guard<std::mutex> lock(g_samplerMutex);
        if (g_biasMade != bias) {
            for (auto& [game, ours] : g_biased) ours->Release();
            g_biased.clear();
            g_biasMade = bias;
        }
        for (UINT i = 0; i < n; ++i) {
            repl[i] = s[i];
            auto m = g_materialSamplers.find(s[i]);
            if (m == g_materialSamplers.end()) continue;
            auto b = g_biased.find(s[i]);
            if (b == g_biased.end()) {
                D3D11_SAMPLER_DESC d = m->second;
                d.MipLODBias = std::max(-16.0f, std::min(15.99f, d.MipLODBias + bias));
                ID3D11SamplerState* mine = nullptr;
                auto create = Orig<CreateSamplerFn>(g_device, kCreateSamplerState);
                t_busy = true;
                const HRESULT hr = create ? create(g_device, &d, &mine) : E_FAIL;
                t_busy = false;
                if (FAILED(hr) || !mine) continue;
                b = g_biased.emplace(s[i], mine).first;
            }
            repl[i] = b->second;
            any = true;
        }
    }
    if (any) ++g_samplersSwapped;
    Orig<SetSamplersFn>(c, kPSSetSamplers)(c, start, n, any ? repl : s);
}

void STDMETHODCALLTYPE H_PSSetConstantBuffers(ID3D11DeviceContext* c, UINT start, UINT n, ID3D11Buffer* const* b) {
    if (IsImm(c) && !t_busy && start == 0 && n) g_state.psCb0 = {b ? b[0] : nullptr, 0, 0};
    Orig<SetCbFn>(c, kPSSetConstantBuffers)(c, start, n, b);
}

void STDMETHODCALLTYPE H_PSSetConstantBuffers1(ID3D11DeviceContext1* c, UINT start, UINT n, ID3D11Buffer* const* b,
                                               const UINT* first, const UINT* num) {
    if (IsImm(c) && !t_busy && start == 0 && n)
        g_state.psCb0 = {b ? b[0] : nullptr, first ? first[0] : 0, num ? num[0] : 0};
    Orig<SetCb1Fn>(c, kPSSetConstantBuffers1)(c, start, n, b, first, num);
}

void STDMETHODCALLTYPE H_OMSetRenderTargets(ID3D11DeviceContext* c, UINT n, ID3D11RenderTargetView* const* r,
                                            ID3D11DepthStencilView* d) {
    if (IsImm(c) && !t_busy) {
        g_state.rtv0 = n && r ? r[0] : nullptr;
        g_state.dsv = d;
    }
    Orig<OMSetRTFn>(c, kOMSetRenderTargets)(c, n, r, d);
}

void STDMETHODCALLTYPE H_OMSetRenderTargetsAndUAVs(ID3D11DeviceContext* c, UINT n, ID3D11RenderTargetView* const* r,
                                                    ID3D11DepthStencilView* d, UINT us, UINT un,
                                                    ID3D11UnorderedAccessView* const* u, const UINT* counts) {
    if (IsImm(c) && !t_busy && n != D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL) {
        g_state.rtv0 = n && r ? r[0] : nullptr;
        g_state.dsv = d;
    }
    Orig<OMSetRTUavFn>(c, kOMSetRenderTargetsAndUAVs)(c, n, r, d, us, un, u, counts);
}

void SetViewportsRaw(ID3D11DeviceContext* c, UINT n, const D3D11_VIEWPORT* v) {
    Orig<SetVpFn>(c, kRSSetViewports)(c, n, v);
}

// Scene viewports on the deferred contexts get the sub-pixel jitter (DigimonDLSS UpscalerOnViewports).
void STDMETHODCALLTYPE H_RSSetViewports(ID3D11DeviceContext* c, UINT n, const D3D11_VIEWPORT* vps) {
    Count(C_Viewports);
    if (t_busy || !n || !vps || n > 8) {
        SetViewportsRaw(c, n, vps);
        return;
    }
    const bool immediate = IsImm(c);
    if (immediate) g_state.vp = vps[0];
    int index = -1;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (immediate) g_immJittered = false;
        if (g_jitterLive && g_cfg.jitter && g_renderW > 0 && !immediate && RenderSized(vps[0])) {
            auto it = g_ctxIndex.find(c);
            if (it == g_ctxIndex.end()) it = g_ctxIndex.emplace(c, g_recordIndex).first;
            index = it->second;
        }
    }
    if (index < 0) {
        SetViewportsRaw(c, n, vps);
        return;
    }
    float sx, sy;
    SampleOffset(index, &sx, &sy);
    D3D11_VIEWPORT v[8];
    for (UINT i = 0; i < n; ++i) {
        v[i] = vps[i];
        v[i].TopLeftX -= sx;
        v[i].TopLeftY -= sy;
    }
    SetViewportsRaw(c, n, v);
}

HRESULT STDMETHODCALLTYPE H_FinishCommandList(ID3D11DeviceContext* c, BOOL restore, ID3D11CommandList** list) {
    Count(C_Finish);
    const HRESULT hr = Orig<FinishFn>(c, kFinishCommandList)(c, restore, list);
    if (SUCCEEDED(hr) && list && *list && !t_busy) {
        std::lock_guard<std::mutex> lock(g_mutex);
        auto it = g_ctxIndex.find(c);
        if (it != g_ctxIndex.end()) {
            g_listIndex[*list] = it->second;
            g_ctxIndex.erase(it);
        }
    }
    return hr;
}

void STDMETHODCALLTYPE H_ExecuteCommandList(ID3D11DeviceContext* c, ID3D11CommandList* list, BOOL restore) {
    Count(C_Exec);
    if (IsImm(c) && !t_busy && list) {
        std::lock_guard<std::mutex> lock(g_mutex);
        auto it = g_listIndex.find(list);
        if (it != g_listIndex.end()) {
            ++g_frameIndices[it->second];
            g_listIndex.erase(it);
        }
    }
    Orig<ExecFn>(c, kExecuteCommandList)(c, list, restore);
    if (IsImm(c) && !restore) g_state = PassState();  // the immediate context's state was cleared
}

void STDMETHODCALLTYPE H_ClearState(ID3D11DeviceContext* c) {
    if (IsImm(c) && !t_busy) g_state = PassState();
    Orig<ClearFn>(c, kClearState)(c);
}

// World-space draws on the immediate context before the TAA get the jitter too (DigimonDLSS UpscalerBeforeDraw).
void BeforeDraw(ID3D11DeviceContext* c) {
    const PassState& ps = g_state;
    int screenSlot = -1;
    for (uint32_t i = 0; i < 8 && screenSlot < 0; ++i) {
        if (!ps.psSrv[i] || ps.vp.Width <= 0 || !PsDeclaresSrv(ps.ps, i)) continue;
        ID3D11Resource* r = ViewResource(ps.psSrv[i]);
        if (!r) continue;
        const D3D11_TEXTURE2D_DESC d = DescOf(r);
        if (d.Width >= static_cast<UINT>(ps.vp.Width) && d.Height >= static_cast<UINT>(ps.vp.Height))
            screenSlot = static_cast<int>(i);
    }
    const bool world = IsWorldVs(ps.vs);
    int index = -1;
    bool want = false, logIt = false;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        const bool had = g_immJittered;
        const bool live = g_beforeTaa && g_jitterLive && g_cfg.jitter && ps.dsv;
        const bool sized = live && RenderSized(ps.vp);
        if (sized && world && screenSlot < 0) {
            int best = 0;
            for (const auto& [i, n] : g_frameIndices)
                if (n > best) best = n, index = i;
            want = index >= 0;
        }
        if (live && world) {
            const uint64_t key = (static_cast<uint64_t>(ps.vs) << 32) | ps.ps;
            if (g_immPairsLogged.size() < 64 && g_immPairsLogged.insert(key).second) logIt = true;
        }
        if (want == had) {
            if (logIt) Log("main-context draw before the TAA, vs%08x ps%08x: %s", ps.vs, ps.ps, want ? "jittered" : "not jittered");
            return;
        }
        g_immJittered = want;
    }
    if (logIt) Log("main-context draw before the TAA, vs%08x ps%08x: %s", ps.vs, ps.ps, want ? "jittered" : "not jittered");
    D3D11_VIEWPORT v = ps.vp;
    if (want) {
        float sx, sy;
        SampleOffset(index, &sx, &sy);
        v.TopLeftX -= sx;
        v.TopLeftY -= sy;
    }
    SetViewportsRaw(c, 1, &v);
}

// The game's tonemap at native AA with sharpening on: the game's draw runs, then RCAS on its result.
bool OnTonemap(ID3D11DeviceContext* c, const PassState& ps, bool indexed, UINT count, UINT start, INT base) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_nativeFrame || g_cfg.sharpness <= 0.001f) return false;
    g_nativeFrame = false;
    ID3D11Resource* target = ViewResource(ps.rtv0);
    const UINT w = static_cast<UINT>(ps.vp.Width), h = static_cast<UINT>(ps.vp.Height);
    if (!target || !w || !h || ps.vp.TopLeftX != 0 || ps.vp.TopLeftY != 0) return false;
    const D3D11_TEXTURE2D_DESC td = DescOf(target);
    if (td.Width < w || td.Height < h) return false;
    std::string error;
    if (indexed) Orig<DrawIndexedFn>(c, kDrawIndexed)(c, count, start, base);
    else Orig<DrawFn>(c, kDraw)(c, count, start);
    t_busy = true;
    if (Ensure(g_gpu.ldrIn, td.Width, td.Height, Typed(td.Format), false, false, error, "tonemapped copy")) {
        const D3D11_BOX box = {0, 0, 0, w, h, 1};
        c->CopySubresourceRegion(g_gpu.ldrIn.tex, 0, 0, 0, 0, target, 0, &box);
        ID3D11Texture2D* sharp = Sharpened(c, g_gpu.ldrIn, w, h);
        if (sharp != g_gpu.ldrIn.tex) c->CopySubresourceRegion(target, 0, 0, 0, 0, sharp, 0, &box);
    }
    t_busy = false;
    return true;
}

void OnPresent();

// True: the game's draw is replaced.
bool OnFullscreen(ID3D11DeviceContext* c, bool indexed, UINT count, UINT start, INT base) {
    const PassState ps = g_state;
    {
        static std::unordered_set<uint32_t> seen;
        if (seen.size() < 48 && seen.insert(ps.ps).second)
        {
            std::string binds;
            {
                std::lock_guard<std::mutex> lock(g_shaderMutex);
                auto it = g_binds.find(ps.ps);
                if (it != g_binds.end()) binds = it->second;
            }
            Log("full-screen pass on the main context: ps%08x, %u %s, viewport %gx%g at %g,%g; %s", ps.ps, count,
                indexed ? "indices" : "vertices", ps.vp.Width, ps.vp.Height, ps.vp.TopLeftX, ps.vp.TopLeftY, binds.c_str());
        }
    }
    if (ps.ps && IsTaa(ps.ps)) {
        if (!g_presentLive) OnPresent();  // the frame starts here when Present can't be seen
        return OnTaa(c, ps);
    }
    if (ps.ps == kBlitPs) return OnStretch(c, ps);
    if (ps.ps == kTonemapPs) return OnTonemap(c, ps, indexed, count, start, base);
    return false;
}

void STDMETHODCALLTYPE H_Draw(ID3D11DeviceContext* c, UINT n, UINT start) {
    Count(IsImm(c) ? C_ImmDraw : C_DefDraw);
    if (IsImm(c) && !t_busy) {
        BeforeDraw(c);
        if (n <= 4 && OnFullscreen(c, false, n, start, 0)) return;
    }
    Orig<DrawFn>(c, kDraw)(c, n, start);
}

void STDMETHODCALLTYPE H_DrawIndexed(ID3D11DeviceContext* c, UINT n, UINT start, INT base) {
    Count(IsImm(c) ? C_ImmDraw : C_DefDraw);
    if (IsImm(c) && !t_busy) {
        BeforeDraw(c);
        if (n <= 6 && OnFullscreen(c, true, n, start, base)) return;
    }
    Orig<DrawIndexedFn>(c, kDrawIndexed)(c, n, start, base);
}

typedef void(STDMETHODCALLTYPE* SetCsFn)(ID3D11DeviceContext*, ID3D11ComputeShader*, ID3D11ClassInstance* const*, UINT);
typedef void(STDMETHODCALLTYPE* DispatchFn)(ID3D11DeviceContext*, UINT, UINT, UINT);

void STDMETHODCALLTYPE H_CSSetShader(ID3D11DeviceContext* c, ID3D11ComputeShader* s, ID3D11ClassInstance* const* ci, UINT n) {
    if (!t_busy && s) {
        Count(C_CsSet);
        bool taa;
        {
            std::lock_guard<std::mutex> lock(g_shaderMutex);
            taa = g_taaLikeCs.count(s) != 0;
        }
        if (taa) Count(C_TaaCsSet);
    }
    Orig<SetCsFn>(c, 69)(c, s, ci, n);
}

void STDMETHODCALLTYPE H_Dispatch(ID3D11DeviceContext* c, UINT x, UINT y, UINT z) {
    if (!t_busy) Count(C_Dispatch);
    Orig<DispatchFn>(c, 41)(c, x, y, z);
}

void STDMETHODCALLTYPE H_DrawInstanced(ID3D11DeviceContext* c, UINT n, UINT inst, UINT start, UINT startInst) {
    Count(IsImm(c) ? C_ImmDraw : C_DefDraw);
    if (IsImm(c) && !t_busy) BeforeDraw(c);
    Orig<DrawInstancedFn>(c, kDrawInstanced)(c, n, inst, start, startInst);
}

void STDMETHODCALLTYPE H_DrawIndexedInstanced(ID3D11DeviceContext* c, UINT n, UINT inst, UINT start, INT base, UINT startInst) {
    Count(IsImm(c) ? C_ImmDraw : C_DefDraw);
    if (IsImm(c) && !t_busy) BeforeDraw(c);
    Orig<DrawIndexedInstancedFn>(c, kDrawIndexedInstanced)(c, n, inst, start, base, startInst);
}

void HookContext(ID3D11DeviceContext* c, const char* what) {
    Hook(c,
         {{kPSSetShaderResources, (void*)H_PSSetShaderResources},
          {kPSSetShader, (void*)H_PSSetShader},
          {kPSSetSamplers, (void*)H_PSSetSamplers},
          {kVSSetShader, (void*)H_VSSetShader},
          {kDrawIndexed, (void*)H_DrawIndexed},
          {kDraw, (void*)H_Draw},
          {kPSSetConstantBuffers, (void*)H_PSSetConstantBuffers},
          {kDrawIndexedInstanced, (void*)H_DrawIndexedInstanced},
          {kDrawInstanced, (void*)H_DrawInstanced},
          {kOMSetRenderTargets, (void*)H_OMSetRenderTargets},
          {kOMSetRenderTargetsAndUAVs, (void*)H_OMSetRenderTargetsAndUAVs},
          {kRSSetViewports, (void*)H_RSSetViewports},
          {kExecuteCommandList, (void*)H_ExecuteCommandList},
          {kClearState, (void*)H_ClearState},
          {kFinishCommandList, (void*)H_FinishCommandList},
          {kPSSetConstantBuffers1, (void*)H_PSSetConstantBuffers1},
          {69, (void*)H_CSSetShader},
          {41, (void*)H_Dispatch}},
         what);
}

// ---------------------------------------------------------------- the hooks: device

typedef HRESULT(STDMETHODCALLTYPE* CreatePsFn)(ID3D11Device*, const void*, SIZE_T, ID3D11ClassLinkage*, ID3D11PixelShader**);
typedef HRESULT(STDMETHODCALLTYPE* CreateVsFn)(ID3D11Device*, const void*, SIZE_T, ID3D11ClassLinkage*, ID3D11VertexShader**);
typedef HRESULT(STDMETHODCALLTYPE* CreateDeferredFn)(ID3D11Device*, UINT, ID3D11DeviceContext**);
typedef HRESULT(STDMETHODCALLTYPE* CreateDeferred1Fn)(ID3D11Device1*, UINT, ID3D11DeviceContext1**);

HRESULT STDMETHODCALLTYPE H_CreatePixelShader(ID3D11Device* d, const void* code, SIZE_T size, ID3D11ClassLinkage* l,
                                              ID3D11PixelShader** out) {
    Count(C_CreatePs);
    const HRESULT hr = Orig<CreatePsFn>(d, kCreatePixelShader)(d, code, size, l, out);
    if (SUCCEEDED(hr) && out && *out && !t_busy) RecordShader(*out, code, size, false);
    return hr;
}

HRESULT STDMETHODCALLTYPE H_CreateVertexShader(ID3D11Device* d, const void* code, SIZE_T size, ID3D11ClassLinkage* l,
                                               ID3D11VertexShader** out) {
    Count(C_CreateVs);
    const HRESULT hr = Orig<CreateVsFn>(d, kCreateVertexShader)(d, code, size, l, out);
    if (SUCCEEDED(hr) && out && *out && !t_busy) RecordShader(*out, code, size, true);
    return hr;
}

typedef HRESULT(STDMETHODCALLTYPE* CreateCsFn)(ID3D11Device*, const void*, SIZE_T, ID3D11ClassLinkage*, ID3D11ComputeShader**);
HRESULT STDMETHODCALLTYPE H_CreateComputeShader(ID3D11Device* d, const void* code, SIZE_T size, ID3D11ClassLinkage* l,
                                                ID3D11ComputeShader** out) {
    const HRESULT hr = Orig<CreateCsFn>(d, 18)(d, code, size, l, out);
    if (!t_busy) {
        Count(C_CreateCs);
        if (SUCCEEDED(hr) && out && *out) RecordComputeShader(*out, code, size);
    }
    return hr;
}

typedef HRESULT(STDMETHODCALLTYPE* CheckFormatFn)(ID3D11Device*, DXGI_FORMAT, UINT*);
typedef HRESULT(STDMETHODCALLTYPE* CheckMsFn)(ID3D11Device*, DXGI_FORMAT, UINT, UINT*);
typedef HRESULT(STDMETHODCALLTYPE* CheckFeatureFn)(ID3D11Device*, D3D11_FEATURE, void*, UINT);
std::mutex g_checkMutex;
std::unordered_set<uint64_t> g_checksLogged;
bool FirstCheck(uint64_t key) {
    std::lock_guard<std::mutex> lock(g_checkMutex);
    return g_checksLogged.size() < 160 && g_checksLogged.insert(key).second;
}
HRESULT STDMETHODCALLTYPE H_CheckFormatSupport(ID3D11Device* d, DXGI_FORMAT f, UINT* out) {
    const HRESULT hr = Orig<CheckFormatFn>(d, 29)(d, f, out);
    if (!t_busy && FirstCheck((1ull << 40) | f))
        Log("game asks CheckFormatSupport(format %d): hr 0x%08lx, support 0x%08x", static_cast<int>(f),
            static_cast<unsigned long>(hr), out ? *out : 0u);
    return hr;
}
HRESULT STDMETHODCALLTYPE H_CheckMultisampleQualityLevels(ID3D11Device* d, DXGI_FORMAT f, UINT n, UINT* out) {
    const HRESULT hr = Orig<CheckMsFn>(d, 30)(d, f, n, out);
    if (!t_busy && FirstCheck((2ull << 40) | (static_cast<uint64_t>(n) << 16) | f))
        Log("game asks CheckMultisampleQualityLevels(format %d, %u samples): hr 0x%08lx, levels %u", static_cast<int>(f), n,
            static_cast<unsigned long>(hr), out ? *out : 0u);
    return hr;
}
HRESULT STDMETHODCALLTYPE H_CheckFeatureSupport(ID3D11Device* d, D3D11_FEATURE f, void* data, UINT size) {
    const HRESULT hr = Orig<CheckFeatureFn>(d, 33)(d, f, data, size);
    if (!t_busy && FirstCheck((3ull << 40) | f)) {
        uint32_t v[4] = {};
        if (data && SUCCEEDED(hr)) memcpy(v, data, std::min<UINT>(size, sizeof(v)));
        Log("game asks CheckFeatureSupport(%d): hr 0x%08lx, data %08x %08x %08x %08x", static_cast<int>(f),
            static_cast<unsigned long>(hr), v[0], v[1], v[2], v[3]);
    }
    return hr;
}

typedef HRESULT(STDMETHODCALLTYPE* CreateTex2DFn)(ID3D11Device*, const D3D11_TEXTURE2D_DESC*, const D3D11_SUBRESOURCE_DATA*, ID3D11Texture2D**);
HRESULT STDMETHODCALLTYPE H_CreateTexture2D(ID3D11Device* d, const D3D11_TEXTURE2D_DESC* desc, const D3D11_SUBRESOURCE_DATA* init,
                                            ID3D11Texture2D** out) {
    const HRESULT hr = Orig<CreateTex2DFn>(d, 5)(d, desc, init, out);
    if (!t_busy && desc) {
        static std::atomic<int> failed{0}, targets{0};
        const bool rt = (desc->BindFlags & (D3D11_BIND_RENDER_TARGET | D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_UNORDERED_ACCESS)) != 0;
        if (FAILED(hr) && failed++ < 40)
            Log("CreateTexture2D FAILED 0x%08lx: %ux%u format %d, bind 0x%x, mips %u, array %u, samples %u",
                static_cast<unsigned long>(hr), desc->Width, desc->Height, static_cast<int>(desc->Format), desc->BindFlags,
                desc->MipLevels, desc->ArraySize, desc->SampleDesc.Count);
        else if (SUCCEEDED(hr) && rt && desc->Width >= 256 && targets++ < 120)
            Log("render target: %ux%u format %d, bind 0x%x, samples %u", desc->Width, desc->Height,
                static_cast<int>(desc->Format), desc->BindFlags, desc->SampleDesc.Count);
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE H_CreateSamplerState(ID3D11Device* d, const D3D11_SAMPLER_DESC* desc, ID3D11SamplerState** out) {
    Count(C_CreateSampler);
    const HRESULT hr = Orig<CreateSamplerFn>(d, kCreateSamplerState)(d, desc, out);
    if (SUCCEEDED(hr) && out && *out && desc && !t_busy) {
        std::lock_guard<std::mutex> lock(g_samplerMutex);
        auto b = g_biased.find(*out);  // a reused address: what was kept for the old one goes
        if (b != g_biased.end()) {
            b->second->Release();
            g_biased.erase(b);
        }
        if (IsMaterialSampler(*desc)) g_materialSamplers[*out] = *desc;
        else g_materialSamplers.erase(*out);
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE H_CreateDeferredContext(ID3D11Device* d, UINT flags, ID3D11DeviceContext** out) {
    Count(C_CreateDeferred);
    const HRESULT hr = Orig<CreateDeferredFn>(d, kCreateDeferredContext)(d, flags, out);
    if (SUCCEEDED(hr) && out && *out) HookContext(*out, "deferred context");
    return hr;
}

HRESULT STDMETHODCALLTYPE H_CreateDeferredContext1(ID3D11Device1* d, UINT flags, ID3D11DeviceContext1** out) {
    Count(C_CreateDeferred);
    const HRESULT hr = Orig<CreateDeferred1Fn>(d, kCreateDeferredContext1)(d, flags, out);
    if (SUCCEEDED(hr) && out && *out) HookContext(*out, "deferred context");
    return hr;
}

// ---------------------------------------------------------------- present and the controller

typedef DWORD(WINAPI* XInputGetStateFn)(DWORD, void*);
XInputGetStateFn g_xinput = nullptr;
bool g_padTried = false;
int g_padHeld = 0;
bool g_padLatched = false;
uint64_t g_presents = 0;

struct XState {
    DWORD packet;
    WORD buttons;
    BYTE lt, rt;
    SHORT lx, ly, rx, ry;
};

void PollPad() {
    if (!g_cfg.padToggle) return;
    if (!g_padTried) {
        g_padTried = true;
        for (const wchar_t* n : {L"xinput1_4.dll", L"xinput1_3.dll", L"xinput9_1_0.dll"}) {
            HMODULE m = LoadLibraryW(n);
            if (m && (g_xinput = reinterpret_cast<XInputGetStateFn>(GetProcAddress(m, "XInputGetState")))) break;
        }
        Log("controller toggle: %s", g_xinput ? "XInput found (hold L3 + R3)" : "no XInput");
    }
    if (!g_xinput) return;
    bool both = false;
    for (DWORD i = 0; i < 4 && !both; ++i) {
        XState s = {};
        if (g_xinput(i, &s) != ERROR_SUCCESS) continue;
        static bool seen[4];
        if (!seen[i]) seen[i] = true, Log("controller %lu connected (XInput)", static_cast<unsigned long>(i));
        static WORD last[4];
        static int changes = 0;
        static int stickChanges = 0;
        const bool sticks = ((s.buttons ^ last[i]) & 0x00C0) != 0;
        if (s.buttons != last[i] && (changes < 40 || (sticks && stickChanges < 200))) {
            ++changes;
            if (sticks) ++stickChanges;
            Log("controller %lu buttons 0x%04x", static_cast<unsigned long>(i), s.buttons);
        }
        last[i] = s.buttons;
        both = (s.buttons & 0x00C0) == 0x00C0;  // LEFT_THUMB | RIGHT_THUMB
    }
    if (!both) {
        g_padHeld = 0;
        g_padLatched = false;
        return;
    }
    if (g_padLatched || ++g_padHeld < 2) return;  // both pressed together for a moment
    g_padLatched = true;
    // Off -> Native AA -> Quality -> Balanced -> Performance -> Ultra Performance -> Off
    if (!g_cfg.enabled) g_cfg.enabled = true, g_cfg.mode = 0;
    else if (g_cfg.mode + 1 < kModeCount) ++g_cfg.mode;
    else g_cfg.enabled = false;
    Log("controller: %s", g_cfg.enabled ? kModes[g_cfg.mode].name : "off (game TAA)");
    SaveModeToIni();
    g_reset = true;
    g_upscaleBroken = false;
}

// The settings and the controller: from the heartbeat thread, so they work whatever the game presents through.
void PollSettings() {
    std::lock_guard<std::mutex> lock(g_mutex);
    static int tick = 0;
    if ((++tick % 20) == 0 && IniChanged()) {
        LoadSettings();
        g_reset = true;
        g_upscaleBroken = false;
    }
    PollPad();
}

// Once a frame: at Present, or at the TAA pass when the Present hook never ran.
void OnPresent() {
    ++g_presents;
    float scale;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        ++g_recordIndex;
        if (g_listIndex.size() > 256) g_listIndex.clear();
        g_pending.set = false;
        g_beforeTaa = true;
        g_immJittered = false;
        g_nativeFrame = false;
        // No lower render size before the TAA pass has been found: nothing would bring it back up.
        scale = g_cfg.enabled && !g_upscaleBroken && g_taaSeen ? kModes[g_cfg.mode].scale : 1.0f;
        const float r = scale > 0 ? 1.0f / scale : 1.0f;
        g_jitterPhases = std::min(128, std::max(32, static_cast<int>(std::ceil(8.0f * r * r))));
        if (g_presents == 1) Log("first present");
        if ((g_presents % 3600) == 0)
            Log("frames: %llu MetalFX (%llu upscaled), %llu game TAA%s%s", static_cast<unsigned long long>(g_frames),
                static_cast<unsigned long long>(g_upscaledFrames), static_cast<unsigned long long>(g_fallbacks),
                g_error.empty() ? "" : "; last reason: ", g_error.c_str());
    }
    const bool scaled = SetRenderScale(scale) && scale < 0.999f;
    ApplyRenderScale();
    g_mipBias = scaled && g_cfg.textureDetail ? std::log2(scale) : 0.0f;
}

typedef HRESULT(STDMETHODCALLTYPE* PresentFn)(IDXGISwapChain*, UINT, UINT);
typedef HRESULT(STDMETHODCALLTYPE* Present1Fn)(IDXGISwapChain1*, UINT, UINT, const DXGI_PRESENT_PARAMETERS*);

HRESULT STDMETHODCALLTYPE H_Present(IDXGISwapChain* sc, UINT sync, UINT flags) {
    Count(C_Present);
    g_presentLive = true;
    if (!(flags & DXGI_PRESENT_TEST)) OnPresent();
    return Orig<PresentFn>(sc, kPresent)(sc, sync, flags);
}

HRESULT STDMETHODCALLTYPE H_Present1(IDXGISwapChain1* sc, UINT sync, UINT flags, const DXGI_PRESENT_PARAMETERS* p) {
    Count(C_Present);
    g_presentLive = true;
    if (!(flags & DXGI_PRESENT_TEST)) OnPresent();
    return Orig<Present1Fn>(sc, kPresent1)(sc, sync, flags, p);
}

void HookSwapChain(IUnknown* sc) {
    Count(C_SwapChain);
    Log("swap chain created");
    IDXGISwapChain1* sc1 = nullptr;
    if (SUCCEEDED(sc->QueryInterface(__uuidof(IDXGISwapChain1), reinterpret_cast<void**>(&sc1))) && sc1) {
        Hook(sc1, {{kPresent, (void*)H_Present}, {kPresent1, (void*)H_Present1}}, "swap chain");
        sc1->Release();
        return;
    }
    IDXGISwapChain* sc0 = nullptr;
    if (SUCCEEDED(sc->QueryInterface(__uuidof(IDXGISwapChain), reinterpret_cast<void**>(&sc0))) && sc0) {
        Hook(sc0, {{kPresent, (void*)H_Present}}, "swap chain (DXGI 1.0)");
        sc0->Release();
        return;
    }
    Log("swap chain: neither IDXGISwapChain1 nor IDXGISwapChain (not hooked)");
}

typedef HRESULT(STDMETHODCALLTYPE* CreateSwapChainFn)(IDXGIFactory*, IUnknown*, DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain**);
typedef HRESULT(STDMETHODCALLTYPE* CreateSwapChainHwndFn)(IDXGIFactory2*, IUnknown*, HWND, const DXGI_SWAP_CHAIN_DESC1*,
                                                          const DXGI_SWAP_CHAIN_FULLSCREEN_DESC*, IDXGIOutput*,
                                                          IDXGISwapChain1**);

HRESULT STDMETHODCALLTYPE H_CreateSwapChain(IDXGIFactory* f, IUnknown* dev, DXGI_SWAP_CHAIN_DESC* d, IDXGISwapChain** out) {
    const HRESULT hr = Orig<CreateSwapChainFn>(f, kCreateSwapChain)(f, dev, d, out);
    if (SUCCEEDED(hr) && out && *out) HookSwapChain(*out);
    return hr;
}

HRESULT STDMETHODCALLTYPE H_CreateSwapChainForHwnd(IDXGIFactory2* f, IUnknown* dev, HWND w, const DXGI_SWAP_CHAIN_DESC1* d,
                                                   const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* fs, IDXGIOutput* o,
                                                   IDXGISwapChain1** out) {
    const HRESULT hr = Orig<CreateSwapChainHwndFn>(f, kCreateSwapChainForHwnd)(f, dev, w, d, fs, o, out);
    if (SUCCEEDED(hr) && out && *out) HookSwapChain(*out);
    return hr;
}

// ---- what the adapter reports --------------------------------------------------------------
typedef HRESULT(STDMETHODCALLTYPE* AdDescFn)(IDXGIAdapter*, void*);
typedef HRESULT(STDMETHODCALLTYPE* AdVmiFn)(IDXGIAdapter3*, UINT, DXGI_MEMORY_SEGMENT_GROUP, DXGI_QUERY_VIDEO_MEMORY_INFO*);
std::atomic<int> g_descLogs{0};

// DXGI_ADAPTER_DESC, DESC1, DESC2 and DESC3 share the layout up to the memory sizes.
void RaiseMemory(void* d, const char* which) {
    auto* desc = static_cast<DXGI_ADAPTER_DESC*>(d);
    const SIZE_T before = desc->DedicatedVideoMemory;
    if (g_cfg.videoMemoryMB > 0) {
        const SIZE_T want = static_cast<SIZE_T>(g_cfg.videoMemoryMB) << 20;
        if (desc->DedicatedVideoMemory < want) desc->DedicatedVideoMemory = want;
    }
    if (g_descLogs++ < 12)
        Log("game reads the adapter (%s): video memory %llu MB, reported as %llu MB", which,
            static_cast<unsigned long long>(before >> 20), static_cast<unsigned long long>(desc->DedicatedVideoMemory >> 20));
}
HRESULT STDMETHODCALLTYPE H_AdGetDesc(IDXGIAdapter* a, void* d) {
    const HRESULT hr = Orig<AdDescFn>(a, 8)(a, d);
    if (SUCCEEDED(hr) && d && !t_busy) RaiseMemory(d, "GetDesc");
    return hr;
}
HRESULT STDMETHODCALLTYPE H_AdGetDesc1(IDXGIAdapter* a, void* d) {
    const HRESULT hr = Orig<AdDescFn>(a, 10)(a, d);
    if (SUCCEEDED(hr) && d && !t_busy) RaiseMemory(d, "GetDesc1");
    return hr;
}
HRESULT STDMETHODCALLTYPE H_AdGetDesc2(IDXGIAdapter* a, void* d) {
    const HRESULT hr = Orig<AdDescFn>(a, 11)(a, d);
    if (SUCCEEDED(hr) && d && !t_busy) RaiseMemory(d, "GetDesc2");
    return hr;
}
HRESULT STDMETHODCALLTYPE H_AdQueryVmi(IDXGIAdapter3* a, UINT node, DXGI_MEMORY_SEGMENT_GROUP g, DXGI_QUERY_VIDEO_MEMORY_INFO* i) {
    const HRESULT hr = Orig<AdVmiFn>(a, 14)(a, node, g, i);
    static std::atomic<int> logs{0};
    if (SUCCEEDED(hr) && i && !t_busy && logs++ < 6)
        Log("game asks QueryVideoMemoryInfo(%d): budget %llu MB, used %llu MB (left as is)", static_cast<int>(g),
            static_cast<unsigned long long>(i->Budget >> 20), static_cast<unsigned long long>(i->CurrentUsage >> 20));
    return hr;
}
void HookAdapter(void* a) {
    // The game enumerates adapters every frame: hook only a few, and only when asked to.
    static std::atomic<int> hooked{0};
    if (!a || g_cfg.videoMemoryMB <= 0 || hooked.load() >= 4) return;
    ++hooked;
    IDXGIAdapter3* a3 = nullptr;
    const bool v3 = SUCCEEDED(static_cast<IUnknown*>(a)->QueryInterface(__uuidof(IDXGIAdapter3), reinterpret_cast<void**>(&a3))) && a3 == a;
    if (a3) a3->Release();
    if (v3)
        Hook(a, {{8, (void*)H_AdGetDesc}, {10, (void*)H_AdGetDesc1}, {11, (void*)H_AdGetDesc2}, {14, (void*)H_AdQueryVmi}}, "DXGI adapter");
    else
        Hook(a, {{8, (void*)H_AdGetDesc}}, "DXGI adapter (basic)");
}
typedef HRESULT(STDMETHODCALLTYPE* EnumAdFn)(IDXGIFactory*, UINT, void**);
typedef HRESULT(STDMETHODCALLTYPE* EnumAdLuidFn)(IDXGIFactory*, LUID, REFIID, void**);
typedef HRESULT(STDMETHODCALLTYPE* EnumAdPrefFn)(IDXGIFactory*, UINT, DXGI_GPU_PREFERENCE, REFIID, void**);
HRESULT STDMETHODCALLTYPE H_EnumAdapters(IDXGIFactory* f, UINT i, void** out) {
    const HRESULT hr = Orig<EnumAdFn>(f, 7)(f, i, out);
    if (SUCCEEDED(hr) && out && !t_busy) HookAdapter(*out);
    return hr;
}
HRESULT STDMETHODCALLTYPE H_EnumAdapters1(IDXGIFactory* f, UINT i, void** out) {
    const HRESULT hr = Orig<EnumAdFn>(f, 12)(f, i, out);
    if (SUCCEEDED(hr) && out && !t_busy) HookAdapter(*out);
    return hr;
}
HRESULT STDMETHODCALLTYPE H_EnumAdapterByLuid(IDXGIFactory* f, LUID l, REFIID r, void** out) {
    const HRESULT hr = Orig<EnumAdLuidFn>(f, 26)(f, l, r, out);
    if (SUCCEEDED(hr) && out && !t_busy) HookAdapter(*out);
    return hr;
}
HRESULT STDMETHODCALLTYPE H_EnumAdapterByGpuPreference(IDXGIFactory* f, UINT i, DXGI_GPU_PREFERENCE p, REFIID r, void** out) {
    const HRESULT hr = Orig<EnumAdPrefFn>(f, 29)(f, i, p, r, out);
    if (SUCCEEDED(hr) && out && !t_busy) HookAdapter(*out);
    return hr;
}

void HookFactory(IUnknown* f) {
    {
        IDXGIFactory6* f6 = nullptr;
        const bool v6 = SUCCEEDED(f->QueryInterface(__uuidof(IDXGIFactory6), reinterpret_cast<void**>(&f6))) && f6;
        IDXGIFactory2* fx = nullptr;
        if (SUCCEEDED(f->QueryInterface(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(&fx))) && fx) {
            if (v6 && static_cast<void*>(f6) == static_cast<void*>(fx))
                Hook(fx, {{kCreateSwapChain, (void*)H_CreateSwapChain}, {kCreateSwapChainForHwnd, (void*)H_CreateSwapChainForHwnd},
                          {7, (void*)H_EnumAdapters}, {12, (void*)H_EnumAdapters1}, {26, (void*)H_EnumAdapterByLuid},
                          {29, (void*)H_EnumAdapterByGpuPreference}},
                     "DXGI factory");
            else
                Hook(fx, {{kCreateSwapChain, (void*)H_CreateSwapChain}, {kCreateSwapChainForHwnd, (void*)H_CreateSwapChainForHwnd},
                          {7, (void*)H_EnumAdapters}, {12, (void*)H_EnumAdapters1}},
                     "DXGI factory");
            fx->Release();
        }
        if (f6) f6->Release();
        if (fx) return;
    }
    IDXGIFactory2* f2 = nullptr;
    if (SUCCEEDED(f->QueryInterface(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(&f2))) && f2) {
        Hook(f2, {{kCreateSwapChain, (void*)H_CreateSwapChain}, {kCreateSwapChainForHwnd, (void*)H_CreateSwapChainForHwnd}},
             "DXGI factory");
        f2->Release();
        return;
    }
    IDXGIFactory* f0 = nullptr;
    if (SUCCEEDED(f->QueryInterface(__uuidof(IDXGIFactory), reinterpret_cast<void**>(&f0))) && f0) {
        Hook(f0, {{kCreateSwapChain, (void*)H_CreateSwapChain}}, "DXGI factory (1.0)");
        f0->Release();
    }
}

void OnDevice(ID3D11Device* dev) {
    if (!dev) return;
    if (g_device && g_device != dev) {
        Log("a second D3D11 device (ignored)");
        return;
    }
    g_device = dev;
    Hook(dev,
         {{kCreateVertexShader, (void*)H_CreateVertexShader},
          {kCreatePixelShader, (void*)H_CreatePixelShader},
          {kCreateSamplerState, (void*)H_CreateSamplerState},
          {kCreateDeferredContext, (void*)H_CreateDeferredContext},
          {kCreateDeferredContext1, (void*)H_CreateDeferredContext1},
          {18, (void*)H_CreateComputeShader},
          {29, (void*)H_CheckFormatSupport},
          {5, (void*)H_CreateTexture2D},
          {30, (void*)H_CheckMultisampleQualityLevels},
          {33, (void*)H_CheckFeatureSupport}},
         "D3D11 device");
    ID3D11DeviceContext* imm = nullptr;
    dev->GetImmediateContext(&imm);
    if (imm) {
        g_imm = imm;
        HookContext(imm, "immediate context");
        imm->Release();
    }
    // The factory the device came from: the game may make its swap chain there.
    IDXGIDevice* dxgi = nullptr;
    if (SUCCEEDED(dev->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxgi))) && dxgi) {
        IDXGIAdapter* adapter = nullptr;
        if (SUCCEEDED(dxgi->GetAdapter(&adapter)) && adapter) {
            IDXGIFactory* f = nullptr;
            if (SUCCEEDED(adapter->GetParent(__uuidof(IDXGIFactory), reinterpret_cast<void**>(&f))) && f) {
                HookFactory(f);
                f->Release();
            }
            adapter->Release();
        }
        dxgi->Release();
    }
    Log("D3D11 device ready: feature level 0x%x", static_cast<unsigned>(dev->GetFeatureLevel()));
    {
        IDXGIDevice* dx = nullptr;
        IDXGIAdapter* ad = nullptr;
        DXGI_ADAPTER_DESC ds = {};
        if (SUCCEEDED(dev->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dx))) &&
            SUCCEEDED(dx->GetAdapter(&ad)) && (HookAdapter(ad), true) && SUCCEEDED(ad->GetDesc(&ds)))
            Log("adapter: %ls, vendor %04x device %04x, video memory %llu MB, system %llu MB, shared %llu MB", ds.Description,
                ds.VendorId, ds.DeviceId, static_cast<unsigned long long>(ds.DedicatedVideoMemory >> 20),
                static_cast<unsigned long long>(ds.DedicatedSystemMemory >> 20),
                static_cast<unsigned long long>(ds.SharedSystemMemory >> 20));
        if (ad) ad->Release();
        if (dx) dx->Release();
    }
}

// ---------------------------------------------------------------- the exe's imports

typedef HRESULT(WINAPI* D3D11CreateDeviceFn)(IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL*, UINT,
                                             UINT, ID3D11Device**, D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);
typedef HRESULT(WINAPI* D3D11CreateDeviceAndSwapChainFn)(IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT,
                                                         const D3D_FEATURE_LEVEL*, UINT, UINT, const DXGI_SWAP_CHAIN_DESC*,
                                                         IDXGISwapChain**, ID3D11Device**, D3D_FEATURE_LEVEL*,
                                                         ID3D11DeviceContext**);
typedef HRESULT(WINAPI* CreateFactoryFn)(REFIID, void**);
typedef HRESULT(WINAPI* CreateFactory2Fn)(UINT, REFIID, void**);

D3D11CreateDeviceFn r_CreateDevice = nullptr;
D3D11CreateDeviceAndSwapChainFn r_CreateDeviceAndSwapChain = nullptr;
CreateFactoryFn r_CreateFactory = nullptr, r_CreateFactory1 = nullptr;
CreateFactory2Fn r_CreateFactory2 = nullptr;

HRESULT WINAPI X_D3D11CreateDevice(IDXGIAdapter* a, D3D_DRIVER_TYPE t, HMODULE s, UINT f, const D3D_FEATURE_LEVEL* fl,
                                   UINT n, UINT sdk, ID3D11Device** dev, D3D_FEATURE_LEVEL* got, ID3D11DeviceContext** ctx) {
    const HRESULT hr = r_CreateDevice(a, t, s, f, fl, n, sdk, dev, got, ctx);
    if (SUCCEEDED(hr) && dev && *dev) OnDevice(*dev);
    return hr;
}

HRESULT WINAPI X_D3D11CreateDeviceAndSwapChain(IDXGIAdapter* a, D3D_DRIVER_TYPE t, HMODULE s, UINT f,
                                               const D3D_FEATURE_LEVEL* fl, UINT n, UINT sdk, const DXGI_SWAP_CHAIN_DESC* scd,
                                               IDXGISwapChain** sc, ID3D11Device** dev, D3D_FEATURE_LEVEL* got,
                                               ID3D11DeviceContext** ctx) {
    const HRESULT hr = r_CreateDeviceAndSwapChain(a, t, s, f, fl, n, sdk, scd, sc, dev, got, ctx);
    if (SUCCEEDED(hr) && dev && *dev) OnDevice(*dev);
    if (SUCCEEDED(hr) && sc && *sc) HookSwapChain(*sc);
    return hr;
}

HRESULT WINAPI X_CreateDXGIFactory(REFIID riid, void** out) {
    const HRESULT hr = r_CreateFactory(riid, out);
    if (SUCCEEDED(hr) && out && *out) HookFactory(static_cast<IUnknown*>(*out));
    return hr;
}
HRESULT WINAPI X_CreateDXGIFactory1(REFIID riid, void** out) {
    const HRESULT hr = r_CreateFactory1(riid, out);
    if (SUCCEEDED(hr) && out && *out) HookFactory(static_cast<IUnknown*>(*out));
    return hr;
}
HRESULT WINAPI X_CreateDXGIFactory2(UINT flags, REFIID riid, void** out) {
    const HRESULT hr = r_CreateFactory2(flags, riid, out);
    if (SUCCEEDED(hr) && out && *out) HookFactory(static_cast<IUnknown*>(*out));
    return hr;
}

int PatchImports(HMODULE mod) {
    BYTE* b = reinterpret_cast<BYTE*>(mod);
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(b);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return 0;
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(b + dos->e_lfanew);
    IMAGE_DATA_DIRECTORY* dir = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir->VirtualAddress) return 0;
    int n = 0;
    for (auto* d = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(b + dir->VirtualAddress); d->Name; ++d) {
        auto* names = reinterpret_cast<IMAGE_THUNK_DATA*>(b + (d->OriginalFirstThunk ? d->OriginalFirstThunk : d->FirstThunk));
        auto* iat = reinterpret_cast<IMAGE_THUNK_DATA*>(b + d->FirstThunk);
        for (; names->u1.AddressOfData; ++names, ++iat) {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
            const char* fn = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(b + names->u1.AddressOfData)->Name;
            void* to = nullptr;
            void** keep = nullptr;
            if (!strcmp(fn, "D3D11CreateDevice")) to = (void*)X_D3D11CreateDevice, keep = (void**)&r_CreateDevice;
            else if (!strcmp(fn, "D3D11CreateDeviceAndSwapChain"))
                to = (void*)X_D3D11CreateDeviceAndSwapChain, keep = (void**)&r_CreateDeviceAndSwapChain;
            else if (!strcmp(fn, "CreateDXGIFactory")) to = (void*)X_CreateDXGIFactory, keep = (void**)&r_CreateFactory;
            else if (!strcmp(fn, "CreateDXGIFactory1")) to = (void*)X_CreateDXGIFactory1, keep = (void**)&r_CreateFactory1;
            else if (!strcmp(fn, "CreateDXGIFactory2")) to = (void*)X_CreateDXGIFactory2, keep = (void**)&r_CreateFactory2;
            if (!to) continue;
            DWORD old;
            if (VirtualProtect(&iat->u1.Function, sizeof(void*), PAGE_READWRITE, &old)) {
                *keep = reinterpret_cast<void*>(iat->u1.Function);
                iat->u1.Function = reinterpret_cast<ULONG_PTR>(to);
                VirtualProtect(&iat->u1.Function, sizeof(void*), old, &old);
                Log("import %s hooked", fn);
                ++n;
            }
        }
    }
    return n;
}

DWORD WINAPI Heartbeat(LPVOID) {
    const DWORD start = GetTickCount();
    DWORD next = 5000;
    for (;;) {
        Sleep(50);
        PollSettings();
        const DWORD t = GetTickCount() - start;
        if (t < next) continue;
        next = t < 30000 ? next + 5000 : next + 10000;
        std::string line;
        char buf[64];
        for (int i = 0; i < C_Count; ++i) {
            snprintf(buf, sizeof(buf), "%s%s %llu", i ? ", " : "", kCounterNames[i],
                     static_cast<unsigned long long>(g_count[i].load()));
            line += buf;
        }
        Log("calls: %s", line.c_str());
    }
}

}  // namespace

// For the dinput8.dll that loads this one: nothing to call, the hooks are set in DllMain.
extern "C" __declspec(dllexport) const char* DigimonUpscaleVersion() { return DU_VERSION; }

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID) {
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    DisableThreadLibraryCalls(inst);
    g_start = GetTickCount();
    wchar_t path[MAX_PATH];
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring exe(path);
    g_exeDir = exe.substr(0, exe.find_last_of(L'\\') + 1);
    g_log = _wfopen((g_exeDir + L"DigimonUpscale.log").c_str(), L"w");
    Log("DigimonUpscale " DU_VERSION " (MetalFX Temporal through DXMT; after DigimonDLSS 1.0.5 by GreatDanish, MIT)");
    WriteDefaultIni();
    IniChanged();
    LoadSettings();
    FindRenderScale();
    HookGamePasses();
    const int n = PatchImports(GetModuleHandleW(nullptr));
    Log("%d import(s) hooked in the exe%s", n, n ? "" : " -- the game's device can't be found, nothing will change");
    if (HANDLE h = CreateThread(nullptr, 0, Heartbeat, nullptr, 0, nullptr)) CloseHandle(h);
    return TRUE;
}
