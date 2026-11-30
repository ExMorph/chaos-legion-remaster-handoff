#include "d3d8_native.h"

#include <cstring>

#include "nvk_log.h"
#include "vk_device.h"
#include "vk_resource.h"

namespace nvk {

namespace {

unsigned g_callLogCounter = 0;

// The game's hot path uses DrawPrimitiveUP. Count the vertex payload so N2 can
// compare upload pressure with the DXVK stack even before real rendering.
uint32_t VerticesFor(D3DPRIMITIVETYPE type, uint32_t primitives) {
  uint64_t vertices = 0;
  switch (type) {
    case D3DPT_POINTLIST:
      vertices = primitives;
      break;
    case D3DPT_LINELIST:
      vertices = static_cast<uint64_t>(primitives) * 2u;
      break;
    case D3DPT_LINESTRIP:
      vertices = static_cast<uint64_t>(primitives) + 1u;
      break;
    case D3DPT_TRIANGLELIST:
      vertices = static_cast<uint64_t>(primitives) * 3u;
      break;
    case D3DPT_TRIANGLESTRIP:
    case D3DPT_TRIANGLEFAN:
      vertices = static_cast<uint64_t>(primitives) + 2u;
      break;
    default:
      return 0;
  }
  return vertices > 0x100000u ? 0 : static_cast<uint32_t>(vertices);
}

VkPrimitiveTopology TopologyFor(D3DPRIMITIVETYPE type) {
  switch (type) {
    case D3DPT_POINTLIST:
      return VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
    case D3DPT_LINELIST:
      return VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
    case D3DPT_LINESTRIP:
      return VK_PRIMITIVE_TOPOLOGY_LINE_STRIP;
    case D3DPT_TRIANGLESTRIP:
      return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
    case D3DPT_TRIANGLEFAN:
      return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN;
    default:
      return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  }
}

#define LOG_ONCE(tag)                                       \
  do {                                                      \
    if (++g_callLogCounter <= (TraceEnabled() ? 200000u : 1200u)) { \
      Log("device[%u]: %s", g_callLogCounter, tag);         \
    }                                                       \
  } while (0)

// N3 census: log the first few distinct values per state. This is the source
// of truth for the minimal fixed-function subset we need to emulate.
struct SeenValues {
  uint32_t values[4] = {};
  uint32_t counts[4] = {};
  uint32_t total = 0;

  bool Note(uint32_t value) {
    for (uint32_t i = 0; i < total && i < 4; ++i) {
      if (values[i] == value) {
        ++counts[i];
        return true;
      }
    }
    if (total < 4) {
      values[total] = value;
      counts[total] = 1;
      ++total;
      return false;
    }
    return true;
  }
};

SeenValues g_rsSeen[512];
SeenValues g_tssSeen[8 * 32];
SeenValues g_shaderSeen[2];  // 0 = vertex, 1 = pixel
uint32_t g_rsSeenCount = 0;
uint32_t g_tssSeenCount = 0;

struct FvfCensus {
  uint32_t fvf = 0;
  uint32_t stride = 0;
  uint32_t prim = 0;
  uint32_t calls = 0;
};
FvfCensus g_fvfCensus[128];
size_t g_fvfCensusCount = 0;

void NoteFvf(uint32_t fvf, uint32_t stride, uint32_t prim) {
  for (size_t i = 0; i < g_fvfCensusCount; ++i) {
    FvfCensus& entry = g_fvfCensus[i];
    if (entry.fvf == fvf && entry.stride == stride && entry.prim == prim) {
      ++entry.calls;
      return;
    }
  }
  if (g_fvfCensusCount < 128) {
    FvfCensus& entry = g_fvfCensus[g_fvfCensusCount++];
    entry.fvf = fvf;
    entry.stride = stride;
    entry.prim = prim;
    entry.calls = 1;
    Log("N3 census FVF: fvf=0x%X stride=%u prim=%u", fvf, stride, prim);
  }
}

// N3b census for buffer-backed geometry. SetStreamSource/SetIndices are called
// far too often to log every call, so keep the first few distinct combinations.
struct StreamCensus {
  uint32_t stream = 0;
  uint32_t stride = 0;
  uint32_t fvf = 0;
  uint32_t calls = 0;
};
StreamCensus g_streamCensus[32];
size_t g_streamCensusCount = 0;

void NoteStream(uint32_t stream, uint32_t stride, uint32_t fvf) {
  for (size_t i = 0; i < g_streamCensusCount; ++i) {
    StreamCensus& entry = g_streamCensus[i];
    if (entry.stream == stream && entry.stride == stride && entry.fvf == fvf) {
      ++entry.calls;
      return;
    }
  }
  if (g_streamCensusCount < 32) {
    StreamCensus& entry = g_streamCensus[g_streamCensusCount++];
    entry.stream = stream;
    entry.stride = stride;
    entry.fvf = fvf;
    entry.calls = 1;
    Log("N3b census stream: stream=%u stride=%u fvf=0x%X", stream, stride, fvf);
  }
}

struct IndexCensus {
  uint32_t base = 0;
  uint32_t format = 0;
  uint32_t calls = 0;
};
IndexCensus g_indexCensus[32];
size_t g_indexCensusCount = 0;

void NoteIndices(uint32_t base, uint32_t format) {
  for (size_t i = 0; i < g_indexCensusCount; ++i) {
    IndexCensus& entry = g_indexCensus[i];
    if (entry.base == base && entry.format == format) {
      ++entry.calls;
      return;
    }
  }
  if (g_indexCensusCount < 32) {
    IndexCensus& entry = g_indexCensus[g_indexCensusCount++];
    entry.base = base;
    entry.format = format;
    entry.calls = 1;
    Log("N3b census indices: base=%u format=%u", base, format);
  }
}

class NativeDevice final : public IDirect3DDevice8 {
 public:
  ~NativeDevice() {
    LogStats("device shutdown");
    Log("N3 census totals: fvfs=%zu rs=%u tss=%u vs=%u ps=%u",
        g_fvfCensusCount, g_rsSeenCount, g_tssSeenCount,
        g_shaderSeen[0].total, g_shaderSeen[1].total);
    for (size_t i = 0; i < g_fvfCensusCount; ++i) {
      const FvfCensus& e = g_fvfCensus[i];
      Log("N3 census FVF total: fvf=0x%X stride=%u prim=%u calls=%u", e.fvf,
          e.stride, e.prim, e.calls);
    }
    for (size_t i = 0; i < g_streamCensusCount; ++i) {
      const StreamCensus& e = g_streamCensus[i];
      Log("N3b census stream total: stream=%u stride=%u fvf=0x%X calls=%u",
          e.stream, e.stride, e.fvf, e.calls);
    }
    for (size_t i = 0; i < g_indexCensusCount; ++i) {
      const IndexCensus& e = g_indexCensus[i];
      Log("N3b census indices total: base=%u format=%u calls=%u", e.base,
          e.format, e.calls);
    }
  }

  NativeDevice(IDirect3D8* parent, HWND hwnd,
               const D3DPRESENT_PARAMETERS& params)
      : m_parent(parent), m_hwnd(hwnd), m_params(params) {
    std::memset(m_states, 0, sizeof(m_states));
    std::memset(m_textures, 0, sizeof(m_textures));
    std::memset(m_tss, 0, sizeof(m_tss));
    m_viewport.Width = params.BackBufferWidth;
    m_viewport.Height = params.BackBufferHeight;
    m_viewport.MinZ = 0.0f;
    m_viewport.MaxZ = 1.0f;

    if (!m_backend.Init(hwnd, params.BackBufferWidth,
                        params.BackBufferHeight)) {
      Log("device init failed");
    }
  }

  // ---- IUnknown ----------------------------------------------------------
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
    LOG_ONCE(__func__);
    if (!ppv) return E_POINTER;
    if (IsEqualGUID(riid, NVK_IID_IUnknown) ||
        IsEqualGUID(riid, NVK_IID_IDirect3DDevice8)) {
      *ppv = static_cast<IDirect3DDevice8*>(this);
      AddRef();
      return S_OK;
    }
    *ppv = nullptr;
    return E_NOINTERFACE;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return ++m_refs; }
  ULONG STDMETHODCALLTYPE Release() override { return --m_refs; }

  // ---- Device basics -----------------------------------------------------
HRESULT STDMETHODCALLTYPE TestCooperativeLevel() override {
    LOG_ONCE(__func__);
    return D3D_OK;
  }
UINT STDMETHODCALLTYPE GetAvailableTextureMem() override {
    LOG_ONCE(__func__);
    return 512;
  }
  HRESULT STDMETHODCALLTYPE ResourceManagerDiscardBytes(DWORD) override {
    LOG_ONCE(__func__);
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE GetDirect3D(IDirect3D8** pp) override {
    LOG_ONCE(__func__);
    if (!pp) return D3DERR_INVALIDCALL;
    *pp = m_parent;
    if (m_parent) m_parent->AddRef();
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE GetDeviceCaps(D3DCAPS8* pCaps) override {
    LOG_ONCE(__func__);
    return m_parent ? m_parent->GetDeviceCaps(0, D3DDEVTYPE_HAL, pCaps)
                    : D3DERR_INVALIDCALL;
  }
  HRESULT STDMETHODCALLTYPE GetDisplayMode(D3DDISPLAYMODE* pMode) override {
    LOG_ONCE(__func__);
    if (!pMode) return D3DERR_INVALIDCALL;
    pMode->Width = m_params.BackBufferWidth;
    pMode->Height = m_params.BackBufferHeight;
    pMode->RefreshRate = m_params.FullScreen_RefreshRateInHz;
    pMode->Format = m_params.BackBufferFormat;
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE GetCreationParameters(
      D3DDEVICE_CREATION_PARAMETERS* p) override {
    LOG_ONCE(__func__);
    if (!p) return D3DERR_INVALIDCALL;
    p->AdapterOrdinal = 0;
    p->DeviceType = D3DDEVTYPE_HAL;
    p->hFocusWindow = m_hwnd;
    p->BehaviorFlags = D3DCREATE_SOFTWARE_VERTEXPROCESSING;
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE SetCursorProperties(UINT, UINT,
                                                IDirect3DSurface8*) override {
    LOG_ONCE(__func__);
    return D3D_OK;
  }
void STDMETHODCALLTYPE SetCursorPosition(UINT, UINT, DWORD) override {
    LOG_ONCE(__func__);
  }
WINBOOL STDMETHODCALLTYPE ShowCursor(WINBOOL) override {
    LOG_ONCE(__func__);
    return TRUE;
  }
  HRESULT STDMETHODCALLTYPE CreateAdditionalSwapChain(
      D3DPRESENT_PARAMETERS*, IDirect3DSwapChain8** pp) override {
    LOG_ONCE(__func__);
    if (pp) *pp = nullptr;
    return D3DERR_NOTAVAILABLE;
  }
  HRESULT STDMETHODCALLTYPE Reset(D3DPRESENT_PARAMETERS* p) override {
    LOG_ONCE("Reset");
    if (!p) return D3DERR_INVALIDCALL;
    m_params = *p;
    if (!m_backend.Resize(p->BackBufferWidth, p->BackBufferHeight)) {
      return E_FAIL;
    }
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE Present(const RECT*, const RECT*, HWND,
                                    const RGNDATA*) override {
    LOG_ONCE("Present");
    if (!m_presentLogged) {
      Log("first Present");
      m_presentLogged = true;
    }
    return m_backend.Present();
  }
  HRESULT STDMETHODCALLTYPE GetBackBuffer(UINT, D3DBACKBUFFER_TYPE,
                                          IDirect3DSurface8** pp) override {
    LOG_ONCE("GetBackBuffer -> stub surface");
    if (!pp) return D3DERR_INVALIDCALL;
    *pp = CreateStubSurface(this, m_params.BackBufferWidth,
                            m_params.BackBufferHeight,
                            m_params.BackBufferFormat);
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE GetRasterStatus(D3DRASTER_STATUS* p) override {
    LOG_ONCE(__func__);
    if (p) std::memset(p, 0, sizeof(*p));
    return D3D_OK;
  }
void STDMETHODCALLTYPE SetGammaRamp(DWORD, const D3DGAMMARAMP*) override {
    LOG_ONCE(__func__);
  }
  void STDMETHODCALLTYPE GetGammaRamp(D3DGAMMARAMP* p) override {
    LOG_ONCE(__func__);
    if (p) std::memset(p, 0, sizeof(*p));
  }

  // ---- Resources (N2) ----------------------------------------------------
  HRESULT STDMETHODCALLTYPE CreateTexture(UINT Width, UINT Height, UINT Levels,
                                          DWORD Usage, D3DFORMAT Format,
                                          D3DPOOL Pool,
                                          IDirect3DTexture8** pp) override {
    LOG_ONCE("CreateTexture -> N2 texture");
    if (!pp) return D3DERR_INVALIDCALL;
    *pp = CreateTexture8(&m_backend, this, Width, Height, Levels, Usage, Format,
                         Pool);
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE CreateVolumeTexture(
      UINT, UINT, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL,
      IDirect3DVolumeTexture8** pp) override {
    LOG_ONCE(__func__);
    if (pp) *pp = nullptr;
    return D3DERR_NOTAVAILABLE;
  }
  HRESULT STDMETHODCALLTYPE CreateCubeTexture(UINT EdgeLength, UINT Levels,
                                              DWORD Usage, D3DFORMAT Format,
                                              D3DPOOL Pool,
                                              IDirect3DCubeTexture8** pp) override {
    LOG_ONCE("CreateCubeTexture -> N2 cube texture");
    if (!pp) return D3DERR_INVALIDCALL;
    *pp = CreateCubeTexture8(&m_backend, this, EdgeLength, Levels, Usage, Format,
                             Pool);
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE CreateVertexBuffer(UINT Length, DWORD Usage,
                                               DWORD FVF, D3DPOOL Pool,
                                               IDirect3DVertexBuffer8** pp) override {
    LOG_ONCE("CreateVertexBuffer -> N2 buffer");
    if (!pp) return D3DERR_INVALIDCALL;
    *pp = CreateVertexBuffer8(&m_backend, this, Length, Usage, FVF, Pool);
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE CreateIndexBuffer(UINT Length, DWORD Usage,
                                              D3DFORMAT Format, D3DPOOL Pool,
                                              IDirect3DIndexBuffer8** pp) override {
    LOG_ONCE("CreateIndexBuffer -> N2 buffer");
    if (!pp) return D3DERR_INVALIDCALL;
    *pp = CreateIndexBuffer8(&m_backend, this, Length, Usage, Format, Pool);
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE CreateRenderTarget(UINT Width, UINT Height,
                                               D3DFORMAT Format,
                                               D3DMULTISAMPLE_TYPE, WINBOOL,
                                               IDirect3DSurface8** pp) override {
    LOG_ONCE("CreateRenderTarget -> stub surface");
    if (!pp) return D3DERR_INVALIDCALL;
    *pp = CreateStubSurface(this, Width, Height, Format);
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE CreateDepthStencilSurface(
      UINT Width, UINT Height, D3DFORMAT Format, D3DMULTISAMPLE_TYPE,
      IDirect3DSurface8** pp) override {
    LOG_ONCE("CreateDepthStencilSurface -> stub surface");
    if (!pp) return D3DERR_INVALIDCALL;
    *pp = CreateStubSurface(this, Width, Height, Format);
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE CreateImageSurface(UINT Width, UINT Height,
                                               D3DFORMAT Format,
                                               IDirect3DSurface8** pp) override {
    LOG_ONCE("CreateImageSurface -> stub surface");
    if (!pp) return D3DERR_INVALIDCALL;
    *pp = CreateStubSurface(this, Width, Height, Format);
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE CopyRects(IDirect3DSurface8*, const RECT*, UINT,
                                      IDirect3DSurface8*, const POINT*) override {
    LOG_ONCE(__func__);
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE UpdateTexture(IDirect3DBaseTexture8*,
                                          IDirect3DBaseTexture8*) override {
    LOG_ONCE(__func__);
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE GetFrontBuffer(IDirect3DSurface8*) override {
    LOG_ONCE(__func__);
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE SetRenderTarget(IDirect3DSurface8*,
                                            IDirect3DSurface8*) override {
    LOG_ONCE(__func__);
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE GetRenderTarget(IDirect3DSurface8** pp) override {
    LOG_ONCE(__func__);
    if (!pp) return D3DERR_INVALIDCALL;
    *pp = CreateStubSurface(this, m_params.BackBufferWidth,
                            m_params.BackBufferHeight,
                            m_params.BackBufferFormat);
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE GetDepthStencilSurface(IDirect3DSurface8** pp) override {
    LOG_ONCE(__func__);
    if (!pp) return D3DERR_INVALIDCALL;
    *pp = CreateStubSurface(this, m_params.BackBufferWidth,
                            m_params.BackBufferHeight, D3DFMT_D16);
    return D3D_OK;
  }

  // ---- Scene/state -------------------------------------------------------
  HRESULT STDMETHODCALLTYPE BeginScene() override {
    LOG_ONCE("BeginScene");
    // The game may bracket several scene sections before one Present. Keep a
    // single Vulkan frame open across all of them; the buffer is submitted in
    // Present. Reset the UP scratch cursor only for a genuinely new frame.
    if (m_backend.FrameActive()) return D3D_OK;
    m_upOffset = 0;
    if (!m_backend.BeginFrame(m_clear, m_depth)) {
      Log("BeginFrame failed");
      return E_FAIL;
    }
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE EndScene() override {
    LOG_ONCE("EndScene");
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE Clear(DWORD, const D3DRECT*, DWORD flags,
                                  D3DCOLOR color, float z, DWORD stencil) override {
    LOG_ONCE("Clear");
    if (flags & D3DCLEAR_TARGET) {
      m_clear[0] = static_cast<float>((color >> 16) & 0xFF) / 255.0f;
      m_clear[1] = static_cast<float>((color >> 8) & 0xFF) / 255.0f;
      m_clear[2] = static_cast<float>(color & 0xFF) / 255.0f;
      m_clear[3] = static_cast<float>((color >> 24) & 0xFF) / 255.0f;
    }
    if (flags & D3DCLEAR_ZBUFFER) m_depth = z;
    if (flags & D3DCLEAR_STENCIL) m_stencil = stencil;
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE SetTransform(D3DTRANSFORMSTATETYPE state,
                                         const D3DMATRIX* m) override {
    LOG_ONCE(__func__);
    if (m && state < 16) std::memcpy(&m_transforms[state], m, sizeof(D3DMATRIX));
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE GetTransform(D3DTRANSFORMSTATETYPE state,
                                         D3DMATRIX* m) override {
    LOG_ONCE(__func__);
    if (!m) return D3DERR_INVALIDCALL;
    if (state < 16) {
      std::memcpy(m, &m_transforms[state], sizeof(D3DMATRIX));
    } else {
      std::memset(m, 0, sizeof(D3DMATRIX));
    }
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE MultiplyTransform(D3DTRANSFORMSTATETYPE,
                                              const D3DMATRIX*) override {
    LOG_ONCE(__func__);
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE SetViewport(const D3DVIEWPORT8* p) override {
    LOG_ONCE(__func__);
    if (p) m_viewport = *p;
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE GetViewport(D3DVIEWPORT8* p) override {
    LOG_ONCE(__func__);
    if (!p) return D3DERR_INVALIDCALL;
    *p = m_viewport;
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE SetMaterial(const D3DMATERIAL8*) override {
    LOG_ONCE(__func__);
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE GetMaterial(D3DMATERIAL8* p) override {
    LOG_ONCE(__func__);
    if (p) std::memset(p, 0, sizeof(*p));
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE SetLight(DWORD, const D3DLIGHT8*) override {
    LOG_ONCE(__func__);
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE GetLight(DWORD, D3DLIGHT8* p) override {
    LOG_ONCE(__func__);
    if (p) std::memset(p, 0, sizeof(*p));
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE LightEnable(DWORD, WINBOOL) override {
    LOG_ONCE(__func__);
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE GetLightEnable(DWORD, WINBOOL* p) override {
    LOG_ONCE(__func__);
    if (p) *p = FALSE;
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE SetClipPlane(DWORD, const float*) override {
    LOG_ONCE(__func__);
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE GetClipPlane(DWORD, float* p) override {
    LOG_ONCE(__func__);
    if (p) std::memset(p, 0, sizeof(float) * 4);
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE SetRenderState(D3DRENDERSTATETYPE state,
                                           DWORD value) override {
    LOG_ONCE(__func__);
    if (state < 512) {
      m_states[state] = value;
      if (!g_rsSeen[state].Note(value)) {
        ++g_rsSeenCount;
        Log("N3 census RS: state=%u value=%u", state, value);
      }
    }
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE GetRenderState(D3DRENDERSTATETYPE state,
                                           DWORD* p) override {
    LOG_ONCE(__func__);
    if (!p) return D3DERR_INVALIDCALL;
    *p = state < 512 ? m_states[state] : 0;
    return D3D_OK;
  }
HRESULT STDMETHODCALLTYPE BeginStateBlock() override {
    LOG_ONCE(__func__);
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE EndStateBlock(DWORD* p) override {
    LOG_ONCE(__func__);
    if (p) *p = 1;
    return D3D_OK;
  }
HRESULT STDMETHODCALLTYPE ApplyStateBlock(DWORD) override {
    LOG_ONCE(__func__);
    return D3D_OK;
  }
HRESULT STDMETHODCALLTYPE CaptureStateBlock(DWORD) override {
    LOG_ONCE(__func__);
    return D3D_OK;
  }
HRESULT STDMETHODCALLTYPE DeleteStateBlock(DWORD) override {
    LOG_ONCE(__func__);
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE CreateStateBlock(D3DSTATEBLOCKTYPE,
                                             DWORD* p) override {
    LOG_ONCE(__func__);
    if (p) *p = 1;
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE SetClipStatus(const D3DCLIPSTATUS8*) override {
    LOG_ONCE(__func__);
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE GetClipStatus(D3DCLIPSTATUS8* p) override {
    LOG_ONCE(__func__);
    if (p) std::memset(p, 0, sizeof(*p));
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE GetTexture(DWORD stage,
                                       IDirect3DBaseTexture8** pp) override {
    LOG_ONCE(__func__);
    if (!pp) return D3DERR_INVALIDCALL;
    *pp = stage < 8 ? m_textures[stage] : nullptr;
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE SetTexture(DWORD stage,
                                       IDirect3DBaseTexture8* p) override {
    LOG_ONCE("SetTexture");
    ++Stats().setTextureCalls;
    if (stage < 8) {
      m_textures[stage] = p;
      m_textureViews[stage] = NvkTextureView(p);
      m_textureImages[stage] = NvkTextureImage(p);
    }
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE GetTextureStageState(DWORD stage,
                                                 D3DTEXTURESTAGESTATETYPE type,
                                                 DWORD* p) override {
    LOG_ONCE(__func__);
    if (!p) return D3DERR_INVALIDCALL;
    *p = (stage < 8 && type < 32) ? m_tss[stage][type] : 0;
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE SetTextureStageState(DWORD stage,
                                                 D3DTEXTURESTAGESTATETYPE type,
                                                 DWORD value) override {
    LOG_ONCE(__func__);
    if (stage < 8 && type < 32) {
      m_tss[stage][type] = value;
      const uint32_t key = stage * 32 + type;
      if (!g_tssSeen[key].Note(value)) {
        ++g_tssSeenCount;
        Log("N3 census TSS: stage=%u type=%u value=%u", stage, type, value);
      }
    }
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE ValidateDevice(DWORD* p) override {
    LOG_ONCE(__func__);
    if (p) *p = 1;
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE GetInfo(DWORD, void*, DWORD) override {
    LOG_ONCE(__func__);
    return D3DERR_NOTAVAILABLE;
  }
  HRESULT STDMETHODCALLTYPE SetPaletteEntries(UINT, const PALETTEENTRY*) override {
    LOG_ONCE(__func__);
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE GetPaletteEntries(UINT, PALETTEENTRY* p) override {
    LOG_ONCE(__func__);
    if (p) std::memset(p, 0, sizeof(PALETTEENTRY) * 256);
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE SetCurrentTexturePalette(UINT) override {
    LOG_ONCE(__func__);
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE GetCurrentTexturePalette(UINT* p) override {
    LOG_ONCE(__func__);
    if (p) *p = 0;
    return D3D_OK;
  }

  // ---- Draw (N3/N3b) ------------------------------------------------------
  HRESULT STDMETHODCALLTYPE DrawPrimitive(D3DPRIMITIVETYPE type,
                                          UINT startVertex,
                                          UINT primitiveCount) override {
    LOG_ONCE("DrawPrimitive");
    auto& stats = Stats();
    ++stats.drawCalls;
    ++stats.drawPrimitiveCalls;
    const uint32_t vertices = VerticesFor(type, primitiveCount);
    VkBuffer buffer = NvkVertexBuffer(m_streamBuffer);
    if (!vertices || buffer == VK_NULL_HANDLE || !m_streamStride) return D3D_OK;
    NoteFvf(m_vertexShader, m_streamStride, static_cast<uint32_t>(type));

    NvkDrawDesc draw;
    draw.vertexBuffer = buffer;
    draw.vertexCount = vertices;
    draw.firstVertex = startVertex;
    FillDrawState(draw, type, m_vertexShader, m_streamStride);
    m_backend.RecordDraw(draw);
    return D3D_OK;
  }

  HRESULT STDMETHODCALLTYPE DrawIndexedPrimitive(
      D3DPRIMITIVETYPE type, UINT minIndex, UINT numVertices, UINT startIndex,
      UINT primitiveCount) override {
    LOG_ONCE("DrawIndexedPrimitive");
    auto& stats = Stats();
    ++stats.drawCalls;
    ++stats.drawIndexedCalls;
    (void)minIndex;
    (void)numVertices;
    const uint32_t indices = VerticesFor(type, primitiveCount);
    VkBuffer vertices = NvkVertexBuffer(m_streamBuffer);
    VkBuffer indicesBuffer = NvkIndexBuffer(m_indexBuffer);
    if (!indices || vertices == VK_NULL_HANDLE ||
        indicesBuffer == VK_NULL_HANDLE || !m_streamStride) {
      return D3D_OK;
    }
    NoteFvf(m_vertexShader, m_streamStride, static_cast<uint32_t>(type));

    NvkDrawDesc draw;
    draw.vertexBuffer = vertices;
    draw.indexBuffer = indicesBuffer;
    draw.indexCount = indices;
    draw.firstIndex = startIndex;
    draw.baseVertex = m_baseVertex;
    draw.indexType = NvkIndexTypeFor(m_indexBuffer);
    FillDrawState(draw, type, m_vertexShader, m_streamStride);
    m_backend.RecordDraw(draw);
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE DrawPrimitiveUP(D3DPRIMITIVETYPE type,
                                            UINT primitiveCount,
                                            const void* data,
                                            UINT vertexStride) override {
    LOG_ONCE(__func__);
    auto& stats = Stats();
    ++stats.drawCalls;
    ++stats.drawPrimitiveUpCalls;
    NoteFvf(m_vertexShader, vertexStride, static_cast<uint32_t>(type));
    const uint32_t vertices = VerticesFor(type, primitiveCount);
    const uint64_t bytes64 =
        static_cast<uint64_t>(vertices) * static_cast<uint64_t>(vertexStride);
    if (!vertices || bytes64 > 0x7fffffffu) return D3D_OK;
    const uint32_t offset = StageUpPayload(data, static_cast<uint32_t>(bytes64));
    if (offset == UINT32_MAX) return D3D_OK;

    NvkDrawDesc draw;
    draw.vertexBuffer = m_upScratch ? m_upScratch->Buffer() : VK_NULL_HANDLE;
    draw.vertexOffset = offset;
    draw.vertexCount = vertices;
    FillDrawState(draw, type, m_vertexShader, vertexStride);
    m_backend.RecordDraw(draw);
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE DrawIndexedPrimitiveUP(
      D3DPRIMITIVETYPE type, UINT minVertexIndex, UINT vertexCount,
      UINT primitiveCount, const void* indexData, D3DFORMAT indexFormat,
      const void* vertexData, UINT vertexStride) override {
    LOG_ONCE(__func__);
    auto& stats = Stats();
    ++stats.drawCalls;
    ++stats.drawIndexedPrimitiveUpCalls;
    NoteFvf(m_vertexShader, vertexStride, static_cast<uint32_t>(type));
    const uint32_t indices = VerticesFor(type, primitiveCount);
    const uint32_t indexSize = indexFormat == D3DFMT_INDEX32 ? 4u : 2u;
    const uint64_t indexBytes64 = static_cast<uint64_t>(indices) * indexSize;
    const uint64_t vertexBytes64 =
        static_cast<uint64_t>(vertexCount) * vertexStride;
    if (!indices || !vertexCount || !vertexStride ||
        indexBytes64 > 0x7fffffffu || vertexBytes64 > 0x7fffffffu) {
      return D3D_OK;
    }

    const uint32_t indexOffset =
        StageUpPayload(indexData, static_cast<uint32_t>(indexBytes64));
    const uint32_t vertexOffset =
        StageUpPayload(vertexData, static_cast<uint32_t>(vertexBytes64));
    if (indexOffset == UINT32_MAX || vertexOffset == UINT32_MAX ||
        !m_upScratch) {
      return D3D_OK;
    }

    NvkDrawDesc draw;
    draw.vertexBuffer = m_upScratch->Buffer();
    draw.vertexOffset = vertexOffset;
    draw.vertexCount = vertexCount;
    draw.indexBuffer = m_upScratch->Buffer();
    draw.indexOffset = indexOffset;
    draw.indexCount = indices;
    draw.baseVertex = static_cast<int32_t>(minVertexIndex);
    draw.indexType = indexFormat == D3DFMT_INDEX32 ? VK_INDEX_TYPE_UINT32
                                                   : VK_INDEX_TYPE_UINT16;
    FillDrawState(draw, type, m_vertexShader, vertexStride);
    m_backend.RecordDraw(draw);
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE ProcessVertices(UINT, UINT, UINT,
                                            IDirect3DVertexBuffer8*, DWORD) override {
    LOG_ONCE(__func__);
    return D3D_OK;
  }

  // ---- Shaders (N3) ------------------------------------------------------
  HRESULT STDMETHODCALLTYPE CreateVertexShader(const DWORD*, const DWORD*,
                                               DWORD* p, DWORD) override {
    LOG_ONCE("CreateVertexShader");
    if (p) *p = ++m_shaderHandle;
    return D3D_OK;
  }
HRESULT STDMETHODCALLTYPE SetVertexShader(DWORD handle) override {
    LOG_ONCE(__func__);
    m_vertexShader = handle;
    if (!g_shaderSeen[0].Note(handle)) {
      Log("N3 census VS: handle=0x%X", handle);
    }
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE GetVertexShader(DWORD* p) override {
    LOG_ONCE(__func__);
    if (p) *p = 0;
    return D3D_OK;
  }
HRESULT STDMETHODCALLTYPE DeleteVertexShader(DWORD) override {
    LOG_ONCE(__func__);
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE SetVertexShaderConstant(DWORD, const void*,
                                                    DWORD) override {
    LOG_ONCE(__func__);
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE GetVertexShaderConstant(DWORD, void*, DWORD) override {
    LOG_ONCE(__func__);
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE GetVertexShaderDeclaration(DWORD, void*,
                                                       DWORD*) override {
    LOG_ONCE(__func__);
    return D3DERR_NOTAVAILABLE;
  }
  HRESULT STDMETHODCALLTYPE GetVertexShaderFunction(DWORD, void*, DWORD*) override {
    LOG_ONCE(__func__);
    return D3DERR_NOTAVAILABLE;
  }
  HRESULT STDMETHODCALLTYPE SetStreamSource(UINT stream,
                                            IDirect3DVertexBuffer8* buffer,
                                            UINT stride) override {
    LOG_ONCE("SetStreamSource");
    ++Stats().setStreamSourceCalls;
    NoteStream(stream, stride, static_cast<uint32_t>(m_vertexShader));
    if (stream == 0) {
      m_streamBuffer = buffer;
      m_streamStride = stride;
    }
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE GetStreamSource(UINT stream,
                                            IDirect3DVertexBuffer8** pp,
                                            UINT* pStride) override {
    LOG_ONCE(__func__);
    if (pp) *pp = stream == 0 ? m_streamBuffer : nullptr;
    if (pStride) *pStride = stream == 0 ? m_streamStride : 0;
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE SetIndices(IDirect3DIndexBuffer8* buffer,
                                       UINT baseVertexIndex) override {
    LOG_ONCE("SetIndices");
    ++Stats().setIndicesCalls;
    D3DINDEXBUFFER_DESC desc{};
    uint32_t format = 0;
    if (buffer && buffer->GetDesc(&desc) == D3D_OK) {
      format = static_cast<uint32_t>(desc.Format);
    }
    NoteIndices(baseVertexIndex, format);
    m_indexBuffer = buffer;
    if (baseVertexIndex > 0x7fffffffu) {
      LOG_ONCE("SetIndices base too large");
      m_baseVertex = 0;
    } else {
      m_baseVertex = static_cast<int32_t>(baseVertexIndex);
    }
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE GetIndices(IDirect3DIndexBuffer8** pp,
                                       UINT* pBase) override {
    LOG_ONCE(__func__);
    if (pp) *pp = m_indexBuffer;
    if (pBase) *pBase = m_baseVertex > 0 ? static_cast<UINT>(m_baseVertex) : 0;
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE CreatePixelShader(const DWORD*, DWORD* p) override {
    LOG_ONCE("CreatePixelShader");
    if (p) *p = ++m_shaderHandle;
    return D3D_OK;
  }
HRESULT STDMETHODCALLTYPE SetPixelShader(DWORD handle) override {
    LOG_ONCE(__func__);
    m_pixelShader = handle;
    if (!g_shaderSeen[1].Note(handle)) {
      Log("N3 census PS: handle=0x%X", handle);
    }
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE GetPixelShader(DWORD* p) override {
    LOG_ONCE(__func__);
    if (p) *p = 0;
    return D3D_OK;
  }
HRESULT STDMETHODCALLTYPE DeletePixelShader(DWORD) override {
    LOG_ONCE(__func__);
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE SetPixelShaderConstant(DWORD, const void*,
                                                   DWORD) override {
    LOG_ONCE(__func__);
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE GetPixelShaderConstant(DWORD, void*, DWORD) override {
    LOG_ONCE(__func__);
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE GetPixelShaderFunction(DWORD, void*, DWORD*) override {
    LOG_ONCE(__func__);
    return D3DERR_NOTAVAILABLE;
  }
  HRESULT STDMETHODCALLTYPE DrawRectPatch(UINT, const float*,
                                          const D3DRECTPATCH_INFO*) override {
    LOG_ONCE(__func__);
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE DrawTriPatch(UINT, const float*,
                                         const D3DTRIPATCH_INFO*) override {
    LOG_ONCE(__func__);
    return D3D_OK;
  }
HRESULT STDMETHODCALLTYPE DeletePatch(UINT) override {
    LOG_ONCE(__func__);
    return D3D_OK;
  }
 private:
  void FillDrawState(NvkDrawDesc& draw, D3DPRIMITIVETYPE type, uint32_t fvf,
                     uint32_t stride) {
    draw.topology = TopologyFor(type);
    draw.fvf = fvf;
    draw.stride = stride;
    draw.texture = m_textureViews[0];
    draw.textureImage = m_textureImages[0];

    const float width = static_cast<float>(
        m_viewport.Width ? m_viewport.Width : m_params.BackBufferWidth);
    const float height = static_cast<float>(
        m_viewport.Height ? m_viewport.Height : m_params.BackBufferHeight);
    draw.inverseExtent[0] = width > 0 ? 2.0f / width : 2.0f;
    draw.inverseExtent[1] = height > 0 ? -2.0f / height : -2.0f;
    draw.inverseExtent[2] = m_states[D3DRS_ZENABLE] ? 1.0f : 0.0f;
    draw.inverseExtent[3] = 1.0f;
    draw.inverseOffset[0] =
        -2.0f * static_cast<float>(m_viewport.X) / width - 1.0f;
    draw.inverseOffset[1] =
        2.0f * static_cast<float>(m_viewport.Y) / height + 1.0f;

    draw.colorOp = m_tss[0][D3DTSS_COLOROP];
    draw.colorArg1 = m_tss[0][D3DTSS_COLORARG1];
    draw.colorArg2 = m_tss[0][D3DTSS_COLORARG2];
    draw.alphaOp = m_tss[0][D3DTSS_ALPHAOP];
    draw.alphaArg1 = m_tss[0][D3DTSS_ALPHAARG1];
    draw.alphaArg2 = m_tss[0][D3DTSS_ALPHAARG2];
    draw.alphaTest = m_states[D3DRS_ALPHATESTENABLE];
    draw.magFilter = m_tss[0][D3DTSS_MAGFILTER];
    draw.minFilter = m_tss[0][D3DTSS_MINFILTER];
    draw.addressU = m_tss[0][D3DTSS_ADDRESSU];
    draw.addressV = m_tss[0][D3DTSS_ADDRESSV];
    draw.blendEnable = m_states[D3DRS_ALPHABLENDENABLE];
    draw.srcBlend = m_states[D3DRS_SRCBLEND];
    draw.destBlend = m_states[D3DRS_DESTBLEND];
    draw.cullMode = m_states[D3DRS_CULLMODE];
    draw.depthTest = m_states[D3DRS_ZENABLE];
    draw.depthCompare = m_states[D3DRS_ZFUNC];
    draw.depthWrite = m_states[D3DRS_ZWRITEENABLE];
  }

  // One reusable host-visible buffer for DrawPrimitiveUP payloads. Each draw
  // gets its own slice so all draws in a frame can be replayed into the Vulkan
  // command buffer at present time without overwriting earlier payloads.
  uint32_t StageUpPayload(const void* data, uint32_t bytes) {
    auto& stats = Stats();
    stats.upBytes += bytes;
    if (bytes > stats.maxUpBytes) stats.maxUpBytes = bytes;
    if (!data || !bytes) return UINT32_MAX;

    if (!m_upScratch || m_upScratchBytes < bytes) {
      uint32_t capacity = m_upScratchBytes ? m_upScratchBytes : (1u << 20);
      while (capacity < bytes) {
        if (capacity > 0x40000000u) {
          capacity = bytes;
          break;
        }
        capacity <<= 1;
      }
      auto buffer = std::make_unique<VkGpuBuffer>();
      if (!buffer->Create(&m_backend, capacity)) {
        LOG_ONCE("UP scratch allocation failed");
        return UINT32_MAX;
      }
      m_upScratch = std::move(buffer);
      m_upScratchBytes = capacity;
    }

    const uint32_t offset = (m_upOffset + 15u) & ~15u;
    if (offset > m_upScratchBytes || bytes > m_upScratchBytes - offset) {
      LOG_ONCE("UP scratch exhausted for frame");
      return UINT32_MAX;
    }
    void* dst = m_upScratch->Map(offset, bytes);
    if (!dst) {
      LOG_ONCE("UP scratch map failed");
      return UINT32_MAX;
    }
    std::memcpy(dst, data, bytes);
    m_upScratch->Unlock(bytes);
    m_upOffset = offset + bytes;
    return offset;
  }

  IDirect3D8* m_parent = nullptr;
  HWND m_hwnd = nullptr;
  D3DPRESENT_PARAMETERS m_params{};
  VkBackend m_backend;
  std::unique_ptr<VkGpuBuffer> m_upScratch;
  uint32_t m_upScratchBytes = 0;
  uint32_t m_upOffset = 0;
  ULONG m_refs = 1;
  bool m_presentLogged = false;
  float m_clear[4] = {0.0f, 0.0f, 0.0f, 1.0f};
  float m_depth = 1.0f;
  DWORD m_stencil = 0;
  D3DVIEWPORT8 m_viewport{};
  D3DMATRIX m_transforms[16]{};
  DWORD m_states[512]{};
  IDirect3DBaseTexture8* m_textures[8]{};
  VkImageView m_textureViews[8]{};
  VkImage m_textureImages[8]{};
  DWORD m_tss[8][32]{};
  DWORD m_shaderHandle = 0;
  DWORD m_vertexShader = 0;
  DWORD m_pixelShader = 0;
  IDirect3DVertexBuffer8* m_streamBuffer = nullptr;
  UINT m_streamStride = 0;
  IDirect3DIndexBuffer8* m_indexBuffer = nullptr;
  int32_t m_baseVertex = 0;
};

}  // namespace

IDirect3DDevice8* CreateNativeD3D8Device(IDirect3D8* parent, HWND hwnd,
                                         const D3DPRESENT_PARAMETERS& params) {
  return new NativeDevice(parent, hwnd, params);
}

}  // namespace nvk
