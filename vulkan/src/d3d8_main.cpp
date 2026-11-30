#include "d3d8_native.h"

#include <windows.h>

#include <cstdio>
#include <cstring>

#include "nvk_log.h"

// Diagnostic-only: capture the game's internal MT_MAIN_FRAMEWORK trace calls.
// Enabled with NVK_TRACE_GAME=1; never enabled for normal play.
extern "C" __declspec(dllexport) void WINAPI
LogGameTrace(const char* a, const char* b) {
  nvk::Log("game trace: %s | %s", a ? a : "(null)", b ? b : "(null)");
}

namespace {

struct CodeBp {
  DWORD addr;
  BYTE original;
  const char* tag;
};

CodeBp g_codeBps[] = {
    {0x004e218d, 0, "after init vtable+0x80"},
    {0x004e21a9, 0, "after init vtable+0x84"},
    {0x00401943, 0, "after InitDeviceObjects"},
    {0x00401930, 0, "after 4e2050 init"},
    {0x004019b0, 0, "enter shutdown framework"},
    {0x00401985, 0, "after 540420 init"},
    {0x0053efe9, 0, "after framework vtable+1c"},
    {0x0053efe0, 0, "enter framework shutdown helper"},
};
DWORD g_pendingBp = 0;

DWORD SafeRead(DWORD addr) {
  if (!addr || IsBadReadPtr(reinterpret_cast<const void*>(addr), 4)) return 0;
  return *reinterpret_cast<const DWORD*>(addr);
}

void LogGameState(const char* tag, CONTEXT* ctx) {
  const DWORD framework = SafeRead(0xa5d3c0);
  const DWORD objVtable = SafeRead(ctx->Esi);
  const DWORD renderer = SafeRead(0xb4dbd0);
  const DWORD rendererVt = SafeRead(renderer);
  nvk::Log("BP %s: eax=%08X ebx=%08X ecx=%08X esi=%08X edi=%08X esp=%p ebp=%p "
           "stack=[%08X %08X %08X] objVt=%08X objVt1c=%08X framework=%08X "
           "+14=%08X +1c=%08X renderer=%08X vt=%08X vt80=%08X vt84=%08X",
           tag, ctx->Eax, ctx->Ebx, ctx->Ecx, ctx->Esi, ctx->Edi,
           reinterpret_cast<void*>(ctx->Esp), reinterpret_cast<void*>(ctx->Ebp),
           SafeRead(ctx->Esp), SafeRead(ctx->Esp + 4), SafeRead(ctx->Esp + 8),
           objVtable, objVtable ? SafeRead(objVtable + 0x1c) : 0,
           framework, framework ? SafeRead(framework + 0x14) : 0,
           framework ? SafeRead(framework + 0x1c) : 0,
           renderer, rendererVt, rendererVt ? SafeRead(rendererVt + 0x80) : 0,
           rendererVt ? SafeRead(rendererVt + 0x84) : 0);
}

LONG WINAPI VectoredHandler(PEXCEPTION_POINTERS info) {
  if (!info || !info->ExceptionRecord || !info->ContextRecord) {
    return EXCEPTION_CONTINUE_SEARCH;
  }
  DWORD code = info->ExceptionRecord->ExceptionCode;
  auto* ctx = static_cast<CONTEXT*>(info->ContextRecord);
  const bool noisyIsBadReadPtr =
      code == EXCEPTION_ACCESS_VIOLATION && ctx->Eip == 0x75a2ca9e;
  if ((code == EXCEPTION_BREAKPOINT || code == EXCEPTION_ACCESS_VIOLATION ||
       code == 0xC0000409) && !noisyIsBadReadPtr) {
    nvk::Log("VEH: event code=%08X eip=%08X exaddr=%p", code, ctx->Eip,
             info->ExceptionRecord->ExceptionAddress);
  }

  if (code == EXCEPTION_BREAKPOINT) {
    DWORD addr = ctx->Eip;
    for (CodeBp& bp : g_codeBps) {
      if (bp.addr != addr && bp.addr != addr - 1) continue;
      LogGameState(bp.tag, ctx);
      DWORD old = 0;
      VirtualProtect(reinterpret_cast<void*>(bp.addr), 1, PAGE_EXECUTE_READWRITE, &old);
      *reinterpret_cast<BYTE*>(bp.addr) = bp.original;
      VirtualProtect(reinterpret_cast<void*>(bp.addr), 1, old, &old);
      ctx->Eip = bp.addr;
      ctx->EFlags |= 0x100;  // single-step, then re-arm the breakpoint
      g_pendingBp = bp.addr;
      return EXCEPTION_CONTINUE_EXECUTION;
    }
    return EXCEPTION_CONTINUE_SEARCH;
  }

  if (code == EXCEPTION_SINGLE_STEP && g_pendingBp) {
    for (CodeBp& bp : g_codeBps) {
      if (bp.addr != g_pendingBp) continue;
      DWORD old = 0;
      VirtualProtect(reinterpret_cast<void*>(bp.addr), 1, PAGE_EXECUTE_READWRITE, &old);
      *reinterpret_cast<BYTE*>(bp.addr) = 0xcc;
      VirtualProtect(reinterpret_cast<void*>(bp.addr), 1, old, &old);
      break;
    }
    g_pendingBp = 0;
    ctx->EFlags &= ~0x100u;
    return EXCEPTION_CONTINUE_EXECUTION;
  }

  if (code == EXCEPTION_ACCESS_VIOLATION) {
    nvk::Log("VEH: AV eip=%p eax=%08X ecx=%08X edx=%08X esi=%08X edi=%08X "
             "esp=%p ebp=%p access=%p",
             reinterpret_cast<void*>(ctx->Eip), ctx->Eax, ctx->Ecx, ctx->Edx,
             ctx->Esi, ctx->Edi, reinterpret_cast<void*>(ctx->Esp),
             reinterpret_cast<void*>(ctx->Ebp),
             info->ExceptionRecord->ExceptionInformation[1] ?
                 reinterpret_cast<void*>(info->ExceptionRecord->ExceptionInformation[1]) :
                 nullptr);
  }
  return EXCEPTION_CONTINUE_SEARCH;
}

void InstallCodeBreakpoints() {
  HMODULE game = GetModuleHandle(nullptr);
  if (!game) return;
  for (CodeBp& bp : g_codeBps) {
    bp.original = *reinterpret_cast<BYTE*>(bp.addr);
    DWORD old = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(bp.addr), 1,
                        PAGE_EXECUTE_READWRITE, &old)) {
      nvk::Log("BP install failed at %08X", bp.addr);
      continue;
    }
    *reinterpret_cast<BYTE*>(bp.addr) = 0xcc;
    VirtualProtect(reinterpret_cast<void*>(bp.addr), 1, old, &old);
    nvk::Log("BP installed at %08X (%s)", bp.addr, bp.tag);
  }
}

using FnPostQuitMessage = void(WINAPI*)(int);
using FnDestroyWindow = BOOL(WINAPI*)(HWND);
using FnExitProcess = void(WINAPI*)(UINT);

FnPostQuitMessage g_realPostQuitMessage = nullptr;
FnDestroyWindow g_realDestroyWindow = nullptr;
FnExitProcess g_realExitProcess = nullptr;

extern "C" void WINAPI HookPostQuitMessage(int code) {
  nvk::Log("game: PostQuitMessage(%d)", code);
  if (g_realPostQuitMessage) g_realPostQuitMessage(code);
}

extern "C" BOOL WINAPI HookDestroyWindow(HWND hwnd) {
  nvk::Log("game: DestroyWindow(%p)", static_cast<void*>(hwnd));
  return g_realDestroyWindow ? g_realDestroyWindow(hwnd) : FALSE;
}

extern "C" void WINAPI HookExitProcess(UINT code) {
  nvk::Log("game: ExitProcess(%u)", code);
  if (g_realExitProcess) g_realExitProcess(code);
}

void PatchGameIAT() {
  HMODULE game = GetModuleHandle(nullptr);
  if (!game) return;
  auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(game);
  if (dos->e_magic != IMAGE_DOS_SIGNATURE) return;
  auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(
      reinterpret_cast<char*>(game) + dos->e_lfanew);
  DWORD iatRva = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IAT].VirtualAddress;
  DWORD iatSize = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IAT].Size;
  if (!iatRva || !iatSize) return;

  HMODULE user32 = GetModuleHandleA("user32.dll");
  HMODULE kernel32 = GetModuleHandleA("kernel32.dll");
  struct Target {
    const char* dll;
    HMODULE module;
    const char* name;
    void* replacement;
    void** original;
  };
  Target targets[] = {
      {"user32.dll", user32, "PostQuitMessage",
       reinterpret_cast<void*>(&HookPostQuitMessage),
       reinterpret_cast<void**>(&g_realPostQuitMessage)},
      {"user32.dll", user32, "DestroyWindow",
       reinterpret_cast<void*>(&HookDestroyWindow),
       reinterpret_cast<void**>(&g_realDestroyWindow)},
      {"kernel32.dll", kernel32, "ExitProcess",
       reinterpret_cast<void*>(&HookExitProcess),
       reinterpret_cast<void**>(&g_realExitProcess)},
  };

  DWORD count = iatSize / sizeof(void*);
  auto* first = reinterpret_cast<void**>(reinterpret_cast<char*>(game) + iatRva);
  for (DWORD i = 0; i < count; ++i) {
    for (Target& t : targets) {
      if (!t.module) continue;
      void* fn = reinterpret_cast<void*>(GetProcAddress(t.module, t.name));
      if (!fn || first[i] != fn) continue;
      *t.original = fn;
      DWORD old = 0;
      if (!VirtualProtect(&first[i], sizeof(void*), PAGE_READWRITE, &old)) continue;
      first[i] = t.replacement;
      DWORD dummy = 0;
      VirtualProtect(&first[i], sizeof(void*), old, &dummy);
      nvk::Log("IAT hooked: %s", t.name);
    }
  }
}

void PatchGameTraceCalls() {
  char enable[8] = {};
  if (!GetEnvironmentVariableA("NVK_TRACE_GAME", enable, sizeof(enable)) ||
      enable[0] != '1') {
    return;
  }

  HMODULE game = GetModuleHandle(nullptr);
  if (!game) return;
  auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(game);
  if (dos->e_magic != IMAGE_DOS_SIGNATURE) return;
  auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(
      reinterpret_cast<char*>(game) + dos->e_lfanew);
  if (nt->Signature != IMAGE_NT_SIGNATURE) return;

  IMAGE_SECTION_HEADER* sections = IMAGE_FIRST_SECTION(nt);
  for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
    IMAGE_SECTION_HEADER& s = sections[i];
    if (std::strncmp(reinterpret_cast<const char*>(s.Name), ".text", 5) != 0 ||
        !(s.Characteristics & IMAGE_SCN_MEM_EXECUTE)) {
      continue;
    }

    const DWORD base = reinterpret_cast<DWORD>(game) + s.VirtualAddress;
    const DWORD trace = reinterpret_cast<DWORD>(game) + 0x26E0;
    const DWORD hook = reinterpret_cast<DWORD>(&LogGameTrace);

    for (DWORD off = 0; off + 5 <= s.Misc.VirtualSize; ++off) {
      DWORD addr = base + off;
      auto* bytes = reinterpret_cast<unsigned char*>(addr);
      if (bytes[0] != 0xE8) continue;
      DWORD rel = *reinterpret_cast<const DWORD*>(&bytes[1]);
      if (addr + 5 + rel != trace) continue;

      DWORD old = 0;
      if (!VirtualProtect(bytes, 5, PAGE_EXECUTE_READWRITE, &old)) continue;
      DWORD patch = hook - (addr + 5);
      std::memcpy(&bytes[1], &patch, sizeof(patch));
      DWORD dummy = 0;
      VirtualProtect(bytes, 5, old, &dummy);
      FlushInstructionCache(GetCurrentProcess(), bytes, 5);
    }
  }
  nvk::Log("patched game trace calls");
}

}  // namespace

#include "nvk_log.h"

namespace nvk {

namespace {

class NativeD3D8 final : public IDirect3D8 {
 public:
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
    if (!ppv) return E_POINTER;
    if (IsEqualGUID(riid, NVK_IID_IUnknown) ||
        IsEqualGUID(riid, NVK_IID_IDirect3D8)) {
      *ppv = static_cast<IDirect3D8*>(this);
      AddRef();
      return S_OK;
    }
    *ppv = nullptr;
    return E_NOINTERFACE;
  }

  ULONG STDMETHODCALLTYPE AddRef() override { return ++m_refs; }

  ULONG STDMETHODCALLTYPE Release() override {
    // Deliberately leak: the process exits shortly after the game closes.
    return --m_refs;
  }

  HRESULT STDMETHODCALLTYPE RegisterSoftwareDevice(void*) override {
    return S_OK;
  }

  UINT STDMETHODCALLTYPE GetAdapterCount() override {
    Log("GetAdapterCount -> 1");
    return 1;
  }

  HRESULT STDMETHODCALLTYPE GetAdapterIdentifier(UINT adapter, DWORD flags,
                                                 D3DADAPTER_IDENTIFIER8* p) override {
    Log("GetAdapterIdentifier(%u, %u, p=%p sizeof=%u)", adapter, flags,
        static_cast<void*>(p), static_cast<unsigned>(sizeof(*p)));
    if (!p) return D3DERR_INVALIDCALL;
    std::memset(p, 0, sizeof(*p));
    std::strncpy(p->Driver, "native-vk", sizeof(p->Driver) - 1);
    std::strncpy(p->Description, "Chaos Legion native D3D8 to Vulkan",
                 sizeof(p->Description) - 1);
    return D3D_OK;
  }

  UINT STDMETHODCALLTYPE GetAdapterModeCount(UINT adapter) override {
    Log("GetAdapterModeCount(%u) -> 1", adapter);
    return 1;
  }

  HRESULT STDMETHODCALLTYPE EnumAdapterModes(UINT adapter, UINT Mode,
                                             D3DDISPLAYMODE* pMode) override {
    Log("EnumAdapterModes(%u, %u)", adapter, Mode);
    if (!pMode || Mode != 0) return D3DERR_INVALIDCALL;
    pMode->Width = 640;
    pMode->Height = 480;
    pMode->RefreshRate = 60;
    pMode->Format = D3DFMT_X8R8G8B8;
    return D3D_OK;
  }

  HRESULT STDMETHODCALLTYPE GetAdapterDisplayMode(UINT adapter,
                                                  D3DDISPLAYMODE* pMode) override {
    Log("GetAdapterDisplayMode(%u)", adapter);
    if (!pMode) return D3DERR_INVALIDCALL;
    pMode->Width = static_cast<UINT>(GetSystemMetrics(SM_CXSCREEN));
    pMode->Height = static_cast<UINT>(GetSystemMetrics(SM_CYSCREEN));
    pMode->RefreshRate = 60;
    pMode->Format = D3DFMT_X8R8G8B8;
    return D3D_OK;
  }

  HRESULT STDMETHODCALLTYPE CheckDeviceType(UINT adapter, D3DDEVTYPE type,
                                            D3DFORMAT display,
                                            D3DFORMAT BackBufferFormat,
                                            WINBOOL windowed) override {
    HRESULT hr = IsBackBufferFormat(BackBufferFormat) ? D3D_OK
                                                      : D3DERR_NOTAVAILABLE;
    Log("CheckDeviceType(%u, %u, %u, %u, %d) -> %08X", adapter, type, display,
        BackBufferFormat, windowed, hr);
    return hr;
  }

  HRESULT STDMETHODCALLTYPE CheckDeviceFormat(UINT adapter, D3DDEVTYPE type,
                                              D3DFORMAT adapterFormat,
                                              DWORD usage, D3DRESOURCETYPE res,
                                              D3DFORMAT Format) override {
    // N1 has no real resource formats yet, but the game probes depth/stencil
    // formats here before CreateDevice. Accept the standard D3D8 formats so
    // startup can continue; resource creation remains stubbed until N2.
    HRESULT hr = D3D_OK;
    Log("CheckDeviceFormat(%u, %u, %u, %u, %u, %u) -> %08X", adapter, type,
        adapterFormat, usage, res, Format, hr);
    return hr;
  }

  HRESULT STDMETHODCALLTYPE CheckDeviceMultiSampleType(
      UINT adapter, D3DDEVTYPE type, D3DFORMAT format, WINBOOL windowed,
      D3DMULTISAMPLE_TYPE sampleType) override {
    HRESULT hr = sampleType == D3DMULTISAMPLE_NONE ? D3D_OK
                                                  : D3DERR_NOTAVAILABLE;
    Log("CheckDeviceMultiSampleType(%u, %u, %u, %d, %u) -> %08X", adapter,
        type, format, windowed, sampleType, hr);
    return hr;
  }

  HRESULT STDMETHODCALLTYPE CheckDepthStencilMatch(UINT adapter,
                                                   D3DDEVTYPE type,
                                                   D3DFORMAT adapterFormat,
                                                   D3DFORMAT renderFormat,
                                                   D3DFORMAT Depth) override {
    HRESULT hr = D3D_OK;
    Log("CheckDepthStencilMatch(%u, %u, %u, %u, %u) -> %08X", adapter, type,
        adapterFormat, renderFormat, Depth, hr);
    return hr;
  }

  HRESULT STDMETHODCALLTYPE GetDeviceCaps(UINT adapter, D3DDEVTYPE type,
                                          D3DCAPS8* pCaps) override {
    Log("GetDeviceCaps(%u, %u, p=%p sizeof=%u)", adapter, type,
        static_cast<void*>(pCaps), static_cast<unsigned>(sizeof(*pCaps)));
    if (!pCaps) return D3DERR_INVALIDCALL;
    std::memset(pCaps, 0, sizeof(*pCaps));
    pCaps->DeviceType = D3DDEVTYPE_HAL;
    pCaps->AdapterOrdinal = 0;
    pCaps->Caps = D3DCAPS_READ_SCANLINE;
    pCaps->Caps2 = D3DCAPS2_CANRENDERWINDOWED | D3DCAPS2_DYNAMICTEXTURES;
    pCaps->Caps3 = 0;
    pCaps->PresentationIntervals = D3DPRESENT_INTERVAL_IMMEDIATE;
    pCaps->CursorCaps = D3DCURSORCAPS_COLOR;
    pCaps->DevCaps = D3DDEVCAPS_TEXTURESYSTEMMEMORY |
                     D3DDEVCAPS_DRAWPRIMTLVERTEX;
    pCaps->MaxTextureWidth = 8192;
    pCaps->MaxTextureHeight = 8192;
    pCaps->MaxVolumeExtent = 2048;
    pCaps->MaxTextureRepeat = 8192;
    pCaps->MaxTextureAspectRatio = 8192;
    pCaps->MaxAnisotropy = 16;
    pCaps->MaxVertexW = 1.0e10f;
    pCaps->MaxTextureBlendStages = 8;
    pCaps->MaxSimultaneousTextures = 8;
    pCaps->MaxActiveLights = 8;
    pCaps->MaxUserClipPlanes = 6;
    pCaps->MaxVertexBlendMatrices = 4;
    pCaps->MaxPrimitiveCount = 0xFFFFFF;
    pCaps->MaxVertexIndex = 0xFFFFFF;
    pCaps->MaxStreams = 8;
    pCaps->MaxStreamStride = 1024;
    pCaps->VertexShaderVersion = D3DVS_VERSION(1, 1);
    pCaps->MaxVertexShaderConst = 256;
    pCaps->PixelShaderVersion = D3DPS_VERSION(1, 4);
    return D3D_OK;
  }

  HMONITOR STDMETHODCALLTYPE GetAdapterMonitor(UINT) override {
    return MonitorFromWindow(nullptr, MONITOR_DEFAULTTOPRIMARY);
  }

  HRESULT STDMETHODCALLTYPE CreateDevice(
      UINT, D3DDEVTYPE, HWND hwnd, DWORD, D3DPRESENT_PARAMETERS* pParams,
      IDirect3DDevice8** ppDevice) override {
    if (!pParams || !ppDevice) return D3DERR_INVALIDCALL;
    if (!IsBackBufferFormat(pParams->BackBufferFormat)) {
      Log("CreateDevice: unsupported BackBufferFormat %u",
          static_cast<unsigned>(pParams->BackBufferFormat));
      return D3DERR_INVALIDCALL;
    }

    Log("CreateDevice: %ux%u fmt=%u count=%u windowed=%d depth=%d",
        pParams->BackBufferWidth, pParams->BackBufferHeight,
        static_cast<unsigned>(pParams->BackBufferFormat),
        pParams->BackBufferCount, pParams->Windowed ? 1 : 0,
        pParams->EnableAutoDepthStencil ? 1 : 0);

    *ppDevice = CreateNativeD3D8Device(this, hwnd, *pParams);
    return *ppDevice ? D3D_OK : E_FAIL;
  }

 private:
  static bool IsBackBufferFormat(D3DFORMAT f) {
    return f == D3DFMT_X8R8G8B8 || f == D3DFMT_A8R8G8B8 ||
           f == D3DFMT_R5G6B5;
  }

  ULONG m_refs = 1;
};

}  // namespace

NativeD3D8 g_d3d8;

}  // namespace nvk

extern "C" __declspec(dllexport) IDirect3D8* WINAPI
Direct3DCreate8(UINT SDKVersion) {
  nvk::LogInit();
  nvk::Log("Direct3DCreate8(0x%X)", SDKVersion);
  PatchGameTraceCalls();
  char trace[8] = {};
  if (GetEnvironmentVariableA("NVK_TRACE_GAME", trace, sizeof(trace)) &&
      trace[0] == '1') {
    PatchGameIAT();
    void* veh = AddVectoredExceptionHandler(1, &VectoredHandler);
    nvk::Log("VEH registered=%p", veh);
    char breaks[8] = {};
    if (GetEnvironmentVariableA("NVK_BREAKS", breaks, sizeof(breaks)) &&
        breaks[0] == '1') {
      InstallCodeBreakpoints();
    }
  }
  return &nvk::g_d3d8;
}

namespace {

// Match the D3D8 exports used by the renderhook proxy: the caller passes four
// arguments to ValidatePixelShader and five to ValidateVertexShader. Returning
// from a stdcall function with fewer declared parameters leaks 4 bytes of stack
// on every call and corrupts the game's frame.
HRESULT ValidateShader(const char* tag, char** pErrorString) {
  nvk::Log("%s -> S_OK", tag);
  if (pErrorString) {
    char* text = static_cast<char*>(HeapAlloc(GetProcessHeap(), 0, 1));
    if (text) text[0] = '\0';
    *pErrorString = text;
  }
  return S_OK;
}

}  // namespace

extern "C" __declspec(dllexport) HRESULT WINAPI
ValidatePixelShader(const DWORD*, const void*, BOOL, char** pErrorString) {
  return ValidateShader("ValidatePixelShader", pErrorString);
}

extern "C" __declspec(dllexport) HRESULT WINAPI
ValidateVertexShader(const DWORD*, const DWORD*, const void*, BOOL,
                     char** pErrorString) {
  return ValidateShader("ValidateVertexShader", pErrorString);
}

extern "C" __declspec(dllexport) void WINAPI DebugSetMute() {
  nvk::Log("DebugSetMute");
}

BOOL WINAPI DllMain(HINSTANCE, DWORD reason, LPVOID) {
  if (reason == DLL_PROCESS_DETACH) {
    nvk::Log("DLL_PROCESS_DETACH");
  }
  return TRUE;
}
