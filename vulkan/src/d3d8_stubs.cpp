#include "d3d8_native.h"

#include <algorithm>
#include <cstring>
#include <memory>
#include <unordered_map>

#include "nvk_log.h"
#include "vk_resource.h"

namespace nvk {

namespace {

void UnregisterBuffer(void* key);

class StubSurface final : public IDirect3DSurface8 {
 public:
  StubSurface(IDirect3DDevice8* device, UINT width, UINT height,
              D3DFORMAT format)
      : m_device(device), m_width(width), m_height(height), m_format(format) {
    if (!m_width) m_width = 1;
    if (!m_height) m_height = 1;
    m_bits = new unsigned char[static_cast<size_t>(m_width) * m_height * 4]();
  }

  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
    if (!ppv) return E_POINTER;
    if (IsEqualGUID(riid, NVK_IID_IUnknown) ||
        IsEqualGUID(riid, NVK_IID_IDirect3DSurface8)) {
      *ppv = static_cast<IDirect3DSurface8*>(this);
      AddRef();
      return S_OK;
    }
    *ppv = nullptr;
    return E_NOINTERFACE;
  }

  ULONG STDMETHODCALLTYPE AddRef() override { return ++m_refs; }
  ULONG STDMETHODCALLTYPE Release() override { return --m_refs; }

  HRESULT STDMETHODCALLTYPE GetDevice(IDirect3DDevice8** pp) override {
    if (!pp) return E_POINTER;
    *pp = m_device;
    if (m_device) m_device->AddRef();
    return D3D_OK;
  }

  HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID, const void*, DWORD,
                                           DWORD) override {
    return D3D_OK;
  }

  HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID, void* pData,
                                           DWORD* pSize) override {
    if (pSize) *pSize = 0;
    if (pData) std::memset(pData, 0, 0);
    return D3D_OK;
  }

  HRESULT STDMETHODCALLTYPE FreePrivateData(REFGUID) override { return D3D_OK; }

  HRESULT STDMETHODCALLTYPE GetContainer(REFIID, void** pp) override {
    if (pp) *pp = nullptr;
    return E_NOINTERFACE;
  }

  HRESULT STDMETHODCALLTYPE GetDesc(D3DSURFACE_DESC* pDesc) override {
    if (!pDesc) return D3DERR_INVALIDCALL;
    std::memset(pDesc, 0, sizeof(*pDesc));
    pDesc->Format = m_format;
    pDesc->Type = D3DRTYPE_SURFACE;
    pDesc->Pool = D3DPOOL_SYSTEMMEM;
    pDesc->Size = m_width * m_height * 4;
    pDesc->MultiSampleType = D3DMULTISAMPLE_NONE;
    pDesc->Width = m_width;
    pDesc->Height = m_height;
    return D3D_OK;
  }

  HRESULT STDMETHODCALLTYPE LockRect(D3DLOCKED_RECT* pLocked, const RECT*,
                                     DWORD) override {
    if (!pLocked) return D3DERR_INVALIDCALL;
    pLocked->Pitch = static_cast<INT>(m_width * 4);
    pLocked->pBits = m_bits;
    return D3D_OK;
  }

  HRESULT STDMETHODCALLTYPE UnlockRect() override { return D3D_OK; }

 private:
  IDirect3DDevice8* m_device = nullptr;
  UINT m_width = 1;
  UINT m_height = 1;
  D3DFORMAT m_format = D3DFMT_A8R8G8B8;
  unsigned char* m_bits = nullptr;
  ULONG m_refs = 1;
};

}  // namespace

namespace {

// The game asks for the back buffer / render target on every frame. Allocate
// each distinct surface only once: Release() deliberately does not destroy the
// object, so a fresh allocation per call would exhaust the 32-bit address
// space within seconds.
struct CachedSurface {
  IDirect3DSurface8* surface;
  UINT width;
  UINT height;
  D3DFORMAT format;
};

CachedSurface g_cachedSurfaces[16];
UINT g_cachedSurfaceCount = 0;

}  // namespace

IDirect3DSurface8* CreateStubSurface(IDirect3DDevice8* device, UINT width,
                                     UINT height, D3DFORMAT format) {
  for (UINT i = 0; i < g_cachedSurfaceCount; ++i) {
    CachedSurface& entry = g_cachedSurfaces[i];
    if (entry.width == width && entry.height == height &&
        entry.format == format) {
      entry.surface->AddRef();
      return entry.surface;
    }
  }

  auto* surface = static_cast<IDirect3DSurface8*>(
      new StubSurface(device, width, height, format));
  if (g_cachedSurfaceCount < _countof(g_cachedSurfaces)) {
    CachedSurface& entry = g_cachedSurfaces[g_cachedSurfaceCount++];
    entry.surface = surface;
    entry.width = width;
    entry.height = height;
    entry.format = format;
  }
  return surface;
}

namespace {

class StubResourceBase {
 protected:
  StubResourceBase(IDirect3DDevice8* device, D3DRESOURCETYPE type)
      : m_device(device), m_type(type) {}

  HRESULT ResourceQueryInterface(REFIID riid, void** ppv, void* self) {
    if (!ppv) return E_POINTER;
    if (IsEqualGUID(riid, NVK_IID_IUnknown) ||
        IsEqualGUID(riid, NVK_IID_IDirect3DResource8)) {
      *ppv = self;
      return S_OK;
    }
    *ppv = nullptr;
    return E_NOINTERFACE;
  }

  HRESULT GetDeviceImpl(IDirect3DDevice8** pp) {
    if (!pp) return E_POINTER;
    *pp = m_device;
    if (m_device) m_device->AddRef();
    return D3D_OK;
  }

  HRESULT SetPrivateDataImpl(REFGUID, const void*, DWORD, DWORD) {
    return D3D_OK;
  }

  HRESULT GetPrivateDataImpl(REFGUID, void*, DWORD* pSize) {
    if (pSize) *pSize = 0;
    return D3D_OK;
  }

  HRESULT FreePrivateDataImpl(REFGUID) { return D3D_OK; }

  DWORD SetPriority(DWORD priority) {
    DWORD old = m_priority;
    m_priority = priority;
    return old;
  }

  DWORD GetPriority() { return m_priority; }

  void PreLoad() {}

  D3DRESOURCETYPE GetType() { return m_type; }

  IDirect3DDevice8* m_device = nullptr;
  D3DRESOURCETYPE m_type = D3DRTYPE_SURFACE;
  DWORD m_priority = 0;
  ULONG m_refs = 1;
};

class StubTexture final : public IDirect3DTexture8, public StubResourceBase {
 public:
  StubTexture(VkBackend* backend, IDirect3DDevice8* device, UINT width,
              UINT height, UINT levels, DWORD usage, D3DFORMAT format,
              D3DPOOL pool)
      : StubResourceBase(device, D3DRTYPE_TEXTURE),
        m_width(width ? width : 1),
        m_height(height ? height : 1),
        m_levels(levels ? levels : 1),
        m_usage(usage),
        m_format(format),
        m_pool(pool) {
    m_gpu = std::make_unique<VkTextureResource>(
        backend, m_width, m_height, m_levels, 1, format);
    if (!m_gpu->Valid()) {
      m_bits = new unsigned char[static_cast<size_t>(m_width) * m_height * 4]();
    }
  }

  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
    if (!ppv) return E_POINTER;
    if (IsEqualGUID(riid, NVK_IID_IUnknown) ||
        IsEqualGUID(riid, NVK_IID_IDirect3DResource8) ||
        IsEqualGUID(riid, NVK_IID_IDirect3DBaseTexture8) ||
        IsEqualGUID(riid, NVK_IID_IDirect3DTexture8)) {
      *ppv = static_cast<IDirect3DTexture8*>(this);
      AddRef();
      return S_OK;
    }
    *ppv = nullptr;
    return E_NOINTERFACE;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return ++m_refs; }
  ULONG STDMETHODCALLTYPE Release() override { return --m_refs; }

  HRESULT STDMETHODCALLTYPE GetDevice(IDirect3DDevice8** pp) override {
    return GetDeviceImpl(pp);
  }
  HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID g, const void* d, DWORD s,
                                           DWORD f) override {
    return SetPrivateDataImpl(g, d, s, f);
  }
  HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID g, void* d,
                                           DWORD* s) override {
    return GetPrivateDataImpl(g, d, s);
  }
  HRESULT STDMETHODCALLTYPE FreePrivateData(REFGUID g) override {
    return FreePrivateDataImpl(g);
  }
  DWORD STDMETHODCALLTYPE SetPriority(DWORD p) override {
    return StubResourceBase::SetPriority(p);
  }
  DWORD STDMETHODCALLTYPE GetPriority() override {
    return StubResourceBase::GetPriority();
  }
  void STDMETHODCALLTYPE PreLoad() override { StubResourceBase::PreLoad(); }
  D3DRESOURCETYPE STDMETHODCALLTYPE GetType() override {
    return StubResourceBase::GetType();
  }

  DWORD STDMETHODCALLTYPE SetLOD(DWORD lod) {
    DWORD old = m_lod;
    m_lod = lod;
    return old;
  }
  DWORD STDMETHODCALLTYPE GetLOD() { return m_lod; }
  DWORD STDMETHODCALLTYPE GetLevelCount() { return m_levels; }

  HRESULT STDMETHODCALLTYPE GetLevelDesc(UINT level,
                                         D3DSURFACE_DESC* pDesc) override {
    if (!pDesc) return D3DERR_INVALIDCALL;
    std::memset(pDesc, 0, sizeof(*pDesc));
    pDesc->Format = m_format;
    pDesc->Type = D3DRTYPE_SURFACE;
    pDesc->Usage = m_usage;
    pDesc->Pool = m_pool;
    pDesc->MultiSampleType = D3DMULTISAMPLE_NONE;
    pDesc->Width = std::max(1u, m_width >> level);
    pDesc->Height = std::max(1u, m_height >> level);
    pDesc->Size = pDesc->Width * pDesc->Height * 4;
    return D3D_OK;
  }

  HRESULT STDMETHODCALLTYPE GetSurfaceLevel(UINT level,
                                            IDirect3DSurface8** pp) override {
    if (!pp) return D3DERR_INVALIDCALL;
    *pp = CreateStubSurface(m_device, std::max(1u, m_width >> level),
                            std::max(1u, m_height >> level), m_format);
    return D3D_OK;
  }

  HRESULT STDMETHODCALLTYPE LockRect(UINT level, D3DLOCKED_RECT* pLocked,
                                     const RECT* rect, DWORD flags) override {
    if (!pLocked) return D3DERR_INVALIDCALL;
    if (m_gpu->Valid()) {
      return m_gpu->LockRect(0, level, pLocked, rect, flags);
    }
    pLocked->Pitch = static_cast<INT>(m_width * 4);
    pLocked->pBits = m_bits;
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE UnlockRect(UINT level) override {
    if (m_gpu->Valid()) return m_gpu->UnlockRect(0, level);
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE AddDirtyRect(const RECT*) override { return D3D_OK; }

  VkImageView NvkView() const {
    return m_gpu && m_gpu->Valid() ? m_gpu->LevelView(0, 0) : VK_NULL_HANDLE;
  }
  VkImage NvkImage() const {
    return m_gpu && m_gpu->Valid() ? m_gpu->LevelImage(0, 0) : VK_NULL_HANDLE;
  }

 private:
  std::unique_ptr<VkTextureResource> m_gpu;
  UINT m_width = 1;
  UINT m_height = 1;
  UINT m_levels = 1;
  DWORD m_usage = 0;
  D3DFORMAT m_format = D3DFMT_A8R8G8B8;
  D3DPOOL m_pool = D3DPOOL_MANAGED;
  DWORD m_lod = 0;
  unsigned char* m_bits = nullptr;
};

class StubCubeTexture final : public IDirect3DCubeTexture8,
                              public StubResourceBase {
 public:
  StubCubeTexture(VkBackend* backend, IDirect3DDevice8* device, UINT edge,
                  UINT levels, DWORD usage, D3DFORMAT format, D3DPOOL pool)
      : StubResourceBase(device, D3DRTYPE_CUBETEXTURE),
        m_edge(edge ? edge : 1),
        m_levels(levels ? levels : 1),
        m_usage(usage),
        m_format(format),
        m_pool(pool) {
    m_gpu = std::make_unique<VkTextureResource>(
        backend, m_edge, m_edge, m_levels, 6, format);
    if (!m_gpu->Valid()) {
      m_bits = new unsigned char[static_cast<size_t>(m_edge) * m_edge * 4]();
    }
  }

  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
    if (!ppv) return E_POINTER;
    if (IsEqualGUID(riid, NVK_IID_IUnknown) ||
        IsEqualGUID(riid, NVK_IID_IDirect3DResource8) ||
        IsEqualGUID(riid, NVK_IID_IDirect3DBaseTexture8) ||
        IsEqualGUID(riid, NVK_IID_IDirect3DCubeTexture8)) {
      *ppv = static_cast<IDirect3DCubeTexture8*>(this);
      AddRef();
      return S_OK;
    }
    *ppv = nullptr;
    return E_NOINTERFACE;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return ++m_refs; }
  ULONG STDMETHODCALLTYPE Release() override { return --m_refs; }

  HRESULT STDMETHODCALLTYPE GetDevice(IDirect3DDevice8** pp) override {
    return GetDeviceImpl(pp);
  }
  HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID g, const void* d, DWORD s,
                                           DWORD f) override {
    return SetPrivateDataImpl(g, d, s, f);
  }
  HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID g, void* d,
                                           DWORD* s) override {
    return GetPrivateDataImpl(g, d, s);
  }
  HRESULT STDMETHODCALLTYPE FreePrivateData(REFGUID g) override {
    return FreePrivateDataImpl(g);
  }
  DWORD STDMETHODCALLTYPE SetPriority(DWORD p) override {
    return StubResourceBase::SetPriority(p);
  }
  DWORD STDMETHODCALLTYPE GetPriority() override {
    return StubResourceBase::GetPriority();
  }
  void STDMETHODCALLTYPE PreLoad() override { StubResourceBase::PreLoad(); }
  D3DRESOURCETYPE STDMETHODCALLTYPE GetType() override {
    return StubResourceBase::GetType();
  }

  DWORD STDMETHODCALLTYPE SetLOD(DWORD lod) {
    DWORD old = m_lod;
    m_lod = lod;
    return old;
  }
  DWORD STDMETHODCALLTYPE GetLOD() { return m_lod; }
  DWORD STDMETHODCALLTYPE GetLevelCount() { return m_levels; }

  HRESULT STDMETHODCALLTYPE GetLevelDesc(UINT level,
                                         D3DSURFACE_DESC* pDesc) override {
    if (!pDesc) return D3DERR_INVALIDCALL;
    std::memset(pDesc, 0, sizeof(*pDesc));
    UINT edge = std::max(1u, m_edge >> level);
    pDesc->Format = m_format;
    pDesc->Type = D3DRTYPE_SURFACE;
    pDesc->Usage = m_usage;
    pDesc->Pool = m_pool;
    pDesc->MultiSampleType = D3DMULTISAMPLE_NONE;
    pDesc->Width = edge;
    pDesc->Height = edge;
    pDesc->Size = edge * edge * 4;
    return D3D_OK;
  }

  HRESULT STDMETHODCALLTYPE GetCubeMapSurface(D3DCUBEMAP_FACES, UINT level,
                                              IDirect3DSurface8** pp) override {
    if (!pp) return D3DERR_INVALIDCALL;
    UINT edge = std::max(1u, m_edge >> level);
    *pp = CreateStubSurface(m_device, edge, edge, m_format);
    return D3D_OK;
  }

  HRESULT STDMETHODCALLTYPE LockRect(D3DCUBEMAP_FACES face, UINT level,
                                     D3DLOCKED_RECT* pLocked, const RECT* rect,
                                     DWORD flags) override {
    if (!pLocked) return D3DERR_INVALIDCALL;
    if (m_gpu->Valid()) {
      return m_gpu->LockRect(static_cast<UINT>(face), level, pLocked, rect,
                             flags);
    }
    pLocked->Pitch = static_cast<INT>(m_edge * 4);
    pLocked->pBits = m_bits;
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE UnlockRect(D3DCUBEMAP_FACES face,
                                       UINT level) override {
    if (m_gpu->Valid()) return m_gpu->UnlockRect(static_cast<UINT>(face), level);
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE AddDirtyRect(D3DCUBEMAP_FACES,
                                         const RECT*) override {
    return D3D_OK;
  }

  VkImageView NvkView() const {
    return m_gpu && m_gpu->Valid() ? m_gpu->LevelView(0, 0) : VK_NULL_HANDLE;
  }
  VkImage NvkImage() const {
    return m_gpu && m_gpu->Valid() ? m_gpu->LevelImage(0, 0) : VK_NULL_HANDLE;
  }

 private:
  std::unique_ptr<VkTextureResource> m_gpu;
  UINT m_edge = 1;
  UINT m_levels = 1;
  DWORD m_usage = 0;
  D3DFORMAT m_format = D3DFMT_A8R8G8B8;
  D3DPOOL m_pool = D3DPOOL_MANAGED;
  DWORD m_lod = 0;
  unsigned char* m_bits = nullptr;
};

template <typename Iface, typename Desc>
class StubBuffer : public Iface, public StubResourceBase {
 public:
  StubBuffer(VkBackend* backend, IDirect3DDevice8* device,
             D3DRESOURCETYPE type, UINT length, DWORD usage, D3DPOOL pool)
      : StubResourceBase(device, type),
        m_length(length ? length : 4),
        m_usage(usage),
        m_pool(pool) {
    m_gpu = std::make_unique<VkGpuBuffer>();
    if (!m_gpu->Create(backend, m_length)) {
      m_bits = new unsigned char[m_length]();
    }
  }

  ~StubBuffer() {
    UnregisterBuffer(static_cast<Iface*>(this));
    delete[] m_bits;
  }

  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
    if (!ppv) return E_POINTER;
    if (IsEqualGUID(riid, NVK_IID_IUnknown) ||
        IsEqualGUID(riid, NVK_IID_IDirect3DResource8) ||
        IsEqualGUID(riid, BufferIID())) {
      *ppv = static_cast<Iface*>(this);
      AddRef();
      return S_OK;
    }
    *ppv = nullptr;
    return E_NOINTERFACE;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return ++m_refs; }
  ULONG STDMETHODCALLTYPE Release() override { return --m_refs; }

  HRESULT STDMETHODCALLTYPE GetDevice(IDirect3DDevice8** pp) override {
    return GetDeviceImpl(pp);
  }
  HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID g, const void* d, DWORD s,
                                           DWORD f) override {
    return SetPrivateDataImpl(g, d, s, f);
  }
  HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID g, void* d,
                                           DWORD* s) override {
    return GetPrivateDataImpl(g, d, s);
  }
  HRESULT STDMETHODCALLTYPE FreePrivateData(REFGUID g) override {
    return FreePrivateDataImpl(g);
  }
  DWORD STDMETHODCALLTYPE SetPriority(DWORD p) override {
    return StubResourceBase::SetPriority(p);
  }
  DWORD STDMETHODCALLTYPE GetPriority() override {
    return StubResourceBase::GetPriority();
  }
  void STDMETHODCALLTYPE PreLoad() override { StubResourceBase::PreLoad(); }
  D3DRESOURCETYPE STDMETHODCALLTYPE GetType() override {
    return StubResourceBase::GetType();
  }

  VkBuffer NvkBuffer() const {
    return m_gpu && m_gpu->Valid() ? m_gpu->Buffer() : VK_NULL_HANDLE;
  }

  HRESULT STDMETHODCALLTYPE Lock(UINT offset, UINT size, BYTE** ppData,
                                 DWORD flags) override {
    (void)flags;
    if (!ppData) return D3DERR_INVALIDCALL;
    if (offset >= m_length) offset = 0;
    if (!size || offset + size > m_length) size = m_length - offset;
    m_lockedBytes = size;
    if (m_gpu->Valid()) {
      *ppData = static_cast<BYTE*>(m_gpu->Map(offset, size));
      return *ppData ? D3D_OK : D3DERR_INVALIDCALL;
    }
    *ppData = m_bits + offset;
    return D3D_OK;
  }
  HRESULT STDMETHODCALLTYPE Unlock() override {
    if (m_gpu->Valid()) m_gpu->Unlock(m_lockedBytes);
    m_lockedBytes = 0;
    return D3D_OK;
  }

  HRESULT STDMETHODCALLTYPE GetDesc(Desc* pDesc) override {
    if (!pDesc) return D3DERR_INVALIDCALL;
    std::memset(pDesc, 0, sizeof(*pDesc));
    pDesc->Type = m_type;
    pDesc->Usage = m_usage;
    pDesc->Pool = m_pool;
    pDesc->Size = m_length;
    FillDesc(*pDesc);
    return D3D_OK;
  }

 protected:
  virtual const GUID& BufferIID() const = 0;
  virtual void FillDesc(Desc& desc) = 0;

  std::unique_ptr<VkGpuBuffer> m_gpu;
  UINT m_lockedBytes = 0;
  UINT m_length = 4;
  DWORD m_usage = 0;
  D3DPOOL m_pool = D3DPOOL_MANAGED;
  unsigned char* m_bits = nullptr;
};

class StubVertexBuffer final
    : public StubBuffer<IDirect3DVertexBuffer8, D3DVERTEXBUFFER_DESC> {
 public:
  StubVertexBuffer(VkBackend* backend, IDirect3DDevice8* device, UINT length,
                   DWORD usage, DWORD fvf, D3DPOOL pool)
      : StubBuffer(backend, device, D3DRTYPE_VERTEXBUFFER, length, usage, pool),
        m_fvf(fvf) {}

 protected:
  const GUID& BufferIID() const override { return NVK_IID_IDirect3DVertexBuffer8; }
  void FillDesc(D3DVERTEXBUFFER_DESC& desc) override {
    desc.Format = D3DFMT_VERTEXDATA;
    desc.FVF = m_fvf;
  }

 private:
  DWORD m_fvf = 0;
};

class StubIndexBuffer final
    : public StubBuffer<IDirect3DIndexBuffer8, D3DINDEXBUFFER_DESC> {
 public:
  StubIndexBuffer(VkBackend* backend, IDirect3DDevice8* device, UINT length,
                  DWORD usage, D3DFORMAT format, D3DPOOL pool)
      : StubBuffer(backend, device, D3DRTYPE_INDEXBUFFER, length, usage, pool),
        m_format(format) {}

  VkIndexType NvkIndexType() const {
    return m_format == D3DFMT_INDEX32 ? VK_INDEX_TYPE_UINT32
                                      : VK_INDEX_TYPE_UINT16;
  }

 protected:
  const GUID& BufferIID() const override { return NVK_IID_IDirect3DIndexBuffer8; }
  void FillDesc(D3DINDEXBUFFER_DESC& desc) override { desc.Format = m_format; }

 private:
  D3DFORMAT m_format = D3DFMT_INDEX16;
};

}  // namespace

namespace {

// The D3D8 device needs the Vulkan view/image behind SetTexture. Our resource
// classes are file-local, so register them by interface pointer at creation.
struct TextureBinding {
  VkImageView view;
  VkImage image;
};
std::unordered_map<IDirect3DBaseTexture8*, TextureBinding> g_textureBindings;

void RegisterTexture(IDirect3DBaseTexture8* key, VkImageView view,
                     VkImage image) {
  if (key && view != VK_NULL_HANDLE) g_textureBindings[key] = {view, image};
}

// N3b: the same problem for vertex/index buffers. The device only sees the
// D3D8 interface pointer; the concrete VkGpuBuffer lives in a file-local class.
struct BufferBinding {
  VkBuffer buffer;
  VkIndexType indexType;
};
std::unordered_map<void*, BufferBinding> g_bufferBindings;

void RegisterBuffer(void* key, VkBuffer buffer, VkIndexType indexType) {
  if (key && buffer != VK_NULL_HANDLE) {
    g_bufferBindings[key] = {buffer, indexType};
  }
}

void UnregisterBuffer(void* key) {
  if (key) g_bufferBindings.erase(key);
}

}  // namespace

VkImageView NvkTextureView(IDirect3DBaseTexture8* texture) {
  if (!texture) return VK_NULL_HANDLE;
  auto it = g_textureBindings.find(texture);
  return it != g_textureBindings.end() ? it->second.view : VK_NULL_HANDLE;
}

VkImage NvkTextureImage(IDirect3DBaseTexture8* texture) {
  if (!texture) return VK_NULL_HANDLE;
  auto it = g_textureBindings.find(texture);
  return it != g_textureBindings.end() ? it->second.image : VK_NULL_HANDLE;
}

VkBuffer NvkVertexBuffer(IDirect3DVertexBuffer8* buffer) {
  if (!buffer) return VK_NULL_HANDLE;
  auto it = g_bufferBindings.find(static_cast<void*>(buffer));
  return it != g_bufferBindings.end() ? it->second.buffer : VK_NULL_HANDLE;
}

VkBuffer NvkIndexBuffer(IDirect3DIndexBuffer8* buffer) {
  if (!buffer) return VK_NULL_HANDLE;
  auto it = g_bufferBindings.find(static_cast<void*>(buffer));
  return it != g_bufferBindings.end() ? it->second.buffer : VK_NULL_HANDLE;
}

VkIndexType NvkIndexTypeFor(IDirect3DIndexBuffer8* buffer) {
  if (!buffer) return VK_INDEX_TYPE_UINT16;
  auto it = g_bufferBindings.find(static_cast<void*>(buffer));
  return it != g_bufferBindings.end() ? it->second.indexType
                                      : VK_INDEX_TYPE_UINT16;
}

IDirect3DTexture8* CreateTexture8(VkBackend* backend, IDirect3DDevice8* device,
                                  UINT width, UINT height, UINT levels,
                                  DWORD usage, D3DFORMAT format, D3DPOOL pool) {
  ++Stats().textures;
  const uint64_t imagesBefore = Stats().images;
  auto* texture = new StubTexture(backend, device, width, height, levels,
                                  usage, format, pool);
  Log("CreateTexture %ux%u levels=%u usage=%u fmt=%u pool=%u images=+%llu",
      width, height, levels, usage, static_cast<unsigned>(format), pool,
      static_cast<unsigned long long>(Stats().images - imagesBefore));
  RegisterTexture(texture, texture->NvkView(), texture->NvkImage());
  return texture;
}

IDirect3DCubeTexture8* CreateCubeTexture8(VkBackend* backend,
                                          IDirect3DDevice8* device,
                                          UINT edgeLength, UINT levels,
                                          DWORD usage, D3DFORMAT format,
                                          D3DPOOL pool) {
  ++Stats().cubeTextures;
  const uint64_t imagesBefore = Stats().images;
  auto* texture = new StubCubeTexture(backend, device, edgeLength, levels,
                                      usage, format, pool);
  Log("CreateCubeTexture edge=%u levels=%u fmt=%u pool=%u images=+%llu",
      edgeLength, levels, static_cast<unsigned>(format), pool,
      static_cast<unsigned long long>(Stats().images - imagesBefore));
  RegisterTexture(texture, texture->NvkView(), texture->NvkImage());
  return texture;
}

IDirect3DVertexBuffer8* CreateVertexBuffer8(VkBackend* backend,
                                            IDirect3DDevice8* device,
                                            UINT length, DWORD usage,
                                            DWORD fvf, D3DPOOL pool) {
  ++Stats().buffers;
  auto* buffer = new StubVertexBuffer(backend, device, length, usage, fvf, pool);
  RegisterBuffer(static_cast<IDirect3DVertexBuffer8*>(buffer),
                 buffer->NvkBuffer(), VK_INDEX_TYPE_UINT16);
  return buffer;
}

IDirect3DIndexBuffer8* CreateIndexBuffer8(VkBackend* backend,
                                          IDirect3DDevice8* device,
                                          UINT length, DWORD usage,
                                          D3DFORMAT format, D3DPOOL pool) {
  ++Stats().buffers;
  auto* buffer = new StubIndexBuffer(backend, device, length, usage, format, pool);
  RegisterBuffer(static_cast<IDirect3DIndexBuffer8*>(buffer),
                 buffer->NvkBuffer(), buffer->NvkIndexType());
  return buffer;
}

}  // namespace nvk
