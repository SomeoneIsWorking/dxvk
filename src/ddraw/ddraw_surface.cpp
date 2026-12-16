/*
 * DirectDraw surfaces on DXVK's d3d9. Behaviour as observed in Wine's dlls/ddraw/surface.c.
 */

#include "ddraw_surface.h"
#include "ddraw_log.h"
#include "../util/com/com_guid.h"
#include "ddraw_clipper.h"
#include "ddraw_format.h"
#include "ddraw_interface.h"
#include "ddraw_palette.h"
#include "../util/log/log.h"
#include <algorithm>
#include <cstring>
#include <mutex>

namespace dxvk {

namespace {

bool
GuidLess(const GUID &a, const GUID &b) {
  return std::memcmp(&a, &b, sizeof(GUID)) < 0;
}

int
KeyIndex(DWORD flag) {
  switch (flag) {
  case DDCKEY_DESTBLT:
    return 0;
  case DDCKEY_DESTOVERLAY:
    return 1;
  case DDCKEY_SRCBLT:
    return 2;
  case DDCKEY_SRCOVERLAY:
    return 3;
  default:
    return -1;
  }
}

constexpr DWORD kKeyDescFlags[4] = {DDSD_CKDESTBLT, DDSD_CKDESTOVERLAY, DDSD_CKSRCBLT, DDSD_CKSRCOVERLAY};

uint32_t
FullChainLevels(uint32_t width, uint32_t height) {
  uint32_t levels = 1;
  while (width > 1 || height > 1) {
    width = std::max(width >> 1, 1u);
    height = std::max(height >> 1, 1u);
    levels++;
  }
  return levels;
}

bool
IsBlockFormat(D3DFORMAT format) {
  return format == D3DFMT_DXT1 || format == D3DFMT_DXT2 || format == D3DFMT_DXT3 || format == D3DFMT_DXT4 ||
         format == D3DFMT_DXT5;
}

bool
IsDepthFormat(D3DFORMAT format) {
  return format == D3DFMT_D16 || format == D3DFMT_D24X8 || format == D3DFMT_D24S8 || format == D3DFMT_D32;
}

// A colour in a surface's pixel format as D3DCOLOR, from the format's channel masks.
D3DCOLOR
ColorFromPixel(const DDPIXELFORMAT &pf, DWORD pixel) {
  auto channel = [&](DWORD mask, DWORD fallback) -> DWORD {
    if (!mask)
      return fallback;
    DWORD shift = 0;
    while (!((mask >> shift) & 1))
      shift++;
    DWORD max = mask >> shift;
    return (((pixel & mask) >> shift) * 255 + max / 2) / max;
  };
  if (pf.dwFlags & DDPF_LUMINANCE) {
    DWORD l = channel(pf.dwLuminanceBitMask, 0);
    return D3DCOLOR_ARGB(channel(pf.dwRGBAlphaBitMask, 255), l, l, l);
  }
  return D3DCOLOR_ARGB(
      channel((pf.dwFlags & DDPF_ALPHAPIXELS) ? pf.dwRGBAlphaBitMask : 0, 255), channel(pf.dwRBitMask, 0),
      channel(pf.dwGBitMask, 0), channel(pf.dwBBitMask, 0)
  );
}

DWORD
ReadPixel(const uint8_t *p, uint32_t bytes) {
  switch (bytes) {
  case 1:
    return p[0];
  case 2:
    return p[0] | (p[1] << 8);
  case 3:
    return p[0] | (p[1] << 8) | (p[2] << 16);
  default:
    return p[0] | (p[1] << 8) | (p[2] << 16) | (DWORD(p[3]) << 24);
  }
}

void
WritePixel(uint8_t *p, uint32_t bytes, DWORD v) {
  for (uint32_t i = 0; i < bytes; i++)
    p[i] = uint8_t(v >> (8 * i));
}

bool
RectInside(const RECT &r, uint32_t width, uint32_t height) {
  return r.left >= 0 && r.top >= 0 && r.left < r.right && r.top < r.bottom && r.right <= LONG(width) &&
         r.bottom <= LONG(height);
}

// The surfaces GetDC handed a DC out for, so GetSurfaceFromDC can find them.
std::mutex g_dc_lock;
std::map<HDC, DDrawSurface *> g_dc_surfaces;

} // namespace

void
DDrawDescToDesc2(const DDSURFACEDESC &in, DDSURFACEDESC2 &out) {
  std::memset(&out, 0, sizeof(out));
  out.dwSize = sizeof(out);
  out.dwFlags = in.dwFlags;
  out.dwHeight = in.dwHeight;
  out.dwWidth = in.dwWidth;
  out.lPitch = in.lPitch;
  out.dwBackBufferCount = in.dwBackBufferCount;
  out.dwMipMapCount = in.dwMipMapCount;
  out.dwAlphaBitDepth = in.dwAlphaBitDepth;
  out.lpSurface = in.lpSurface;
  out.ddckCKDestOverlay = in.ddckCKDestOverlay;
  out.ddckCKDestBlt = in.ddckCKDestBlt;
  out.ddckCKSrcOverlay = in.ddckCKSrcOverlay;
  out.ddckCKSrcBlt = in.ddckCKSrcBlt;
  out.ddpfPixelFormat = in.ddpfPixelFormat;
  out.ddsCaps.dwCaps = in.ddsCaps.dwCaps;
  if (in.dwFlags & DDSD_ZBUFFERBITDEPTH) {
    // the old way of asking for a depth buffer: its bit depth alone
    out.dwFlags = (out.dwFlags & ~DDSD_ZBUFFERBITDEPTH) | DDSD_PIXELFORMAT;
    out.dwMipMapCount = 0;
    std::memset(&out.ddpfPixelFormat, 0, sizeof(out.ddpfPixelFormat));
    out.ddpfPixelFormat.dwSize = sizeof(out.ddpfPixelFormat);
    out.ddpfPixelFormat.dwFlags = DDPF_ZBUFFER;
    out.ddpfPixelFormat.dwZBufferBitDepth = in.dwZBufferBitDepth;
  }
}

void
DDrawDesc2ToDesc(const DDSURFACEDESC2 &in, DDSURFACEDESC &out) {
  std::memset(&out, 0, sizeof(out));
  out.dwSize = sizeof(out);
  out.dwFlags = in.dwFlags;
  out.dwHeight = in.dwHeight;
  out.dwWidth = in.dwWidth;
  out.lPitch = in.lPitch;
  out.dwBackBufferCount = in.dwBackBufferCount;
  out.dwMipMapCount = in.dwMipMapCount;
  out.dwAlphaBitDepth = in.dwAlphaBitDepth;
  out.lpSurface = in.lpSurface;
  out.ddckCKDestOverlay = in.ddckCKDestOverlay;
  out.ddckCKDestBlt = in.ddckCKDestBlt;
  out.ddckCKSrcOverlay = in.ddckCKSrcOverlay;
  out.ddckCKSrcBlt = in.ddckCKSrcBlt;
  out.ddpfPixelFormat = in.ddpfPixelFormat;
  out.ddsCaps.dwCaps = in.ddsCaps.dwCaps;
  if (in.ddpfPixelFormat.dwFlags & DDPF_ZBUFFER) {
    out.dwFlags |= DDSD_ZBUFFERBITDEPTH;
    out.dwZBufferBitDepth = in.ddpfPixelFormat.dwZBufferBitDepth;
  }
}

DDrawSurface::DDrawSurface(DDrawInterface *ddraw, const DDSURFACEDESC2 &desc, D3DFORMAT format, DDrawSurface *root)
    : ddraw_(ddraw), desc_(desc), format_(format), root_(root ? root : this), private_data_(GuidLess) {
  if (root_ == this)
    static_cast<IDirectDraw7 *>(ddraw_)->AddRef();
}

DDrawSurface::~DDrawSurface() {
  for (auto *surface : attached_)
    surface->release();
  if (dc_) {
    std::lock_guard lock(g_dc_lock);
    for (auto it = g_dc_surfaces.begin(); it != g_dc_surfaces.end();)
      it = it->second == this ? g_dc_surfaces.erase(it) : std::next(it);
  }
  for (auto &[guid, data] : private_data_) {
    if (data.size() == sizeof(IUnknown *) + 1 && data.back() == 1)
      (*reinterpret_cast<IUnknown **>(data.data()))->Release();
  }
  if (palette_ && isPrimary())
    palette_->setOnPrimary(false);
  if (root_ == this) {
    ddraw_->surfaceDestroyed(this);
    static_cast<IDirectDraw7 *>(ddraw_)->Release();
  }
}

HRESULT
DDrawSurface::create(DDrawInterface *ddraw, DDSURFACEDESC2 &desc, DDrawSurface **ppSurface) {
  *ppSurface = nullptr;
  if (!(desc.dwFlags & DDSD_CAPS)) {
    desc.dwFlags |= DDSD_CAPS;
    desc.ddsCaps.dwCaps = 0;
  }
  DWORD caps = desc.ddsCaps.dwCaps;
  if (desc.dwFlags & DDSD_LPSURFACE) {
    ERR("ddraw: surfaces on the application's memory aren't handled yet");
    return DDERR_UNSUPPORTED;
  }
  if ((caps & DDSCAPS_SYSTEMMEMORY) && (caps & DDSCAPS_VIDEOMEMORY))
    return DDERR_INVALIDCAPS;

  if (caps & DDSCAPS_PRIMARYSURFACE) {
    if (!ddraw->cooperativeLevel())
      return DDERR_NOCOOPERATIVELEVELSET;
    if (ddraw->primary())
      return DDERR_PRIMARYSURFACEALREADYEXISTS;
    if (desc.dwFlags & (DDSD_WIDTH | DDSD_HEIGHT))
      return DDERR_INVALIDPARAMS;
    desc.dwWidth = ddraw->mode().width;
    desc.dwHeight = ddraw->mode().height;
    desc.dwFlags |= DDSD_WIDTH | DDSD_HEIGHT;
    desc.dwFlags &= ~DDSD_PIXELFORMAT;
  } else if (!(desc.dwFlags & DDSD_WIDTH) || !(desc.dwFlags & DDSD_HEIGHT) || !desc.dwWidth || !desc.dwHeight) {
    return DDERR_INVALIDPARAMS;
  }

  D3DFORMAT format;
  if (desc.dwFlags & DDSD_PIXELFORMAT) {
    format = DDrawFormatToD3D9(desc.ddpfPixelFormat);
    if (format == D3DFMT_UNKNOWN) {
      WARN("ddraw: no format for pixel format flags ", desc.ddpfPixelFormat.dwFlags, ", ",
           desc.ddpfPixelFormat.dwRGBBitCount, " bits");
      return DDERR_INVALIDPIXELFORMAT;
    }
  } else if (caps & DDSCAPS_ZBUFFER) {
    return DDERR_INVALIDPIXELFORMAT;
  } else {
    format = DDrawDisplayFormat(ddraw->mode().bpp);
  }
  if (IsDepthFormat(format))
    caps |= DDSCAPS_ZBUFFER;
  DDrawFormatFromD3D9(format, desc.ddpfPixelFormat);
  desc.dwFlags |= DDSD_PIXELFORMAT;

  uint32_t count = 1;
  bool flip = caps & DDSCAPS_FLIP;
  bool mipmaps = (caps & DDSCAPS_MIPMAP) && (caps & DDSCAPS_COMPLEX);
  if (flip) {
    if (!(caps & DDSCAPS_COMPLEX) || !(desc.dwFlags & DDSD_BACKBUFFERCOUNT) || !desc.dwBackBufferCount)
      return DDERR_INVALIDCAPS;
    if ((caps & DDSCAPS_PRIMARYSURFACE) &&
        (ddraw->cooperativeLevel() & (DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN)) != (DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN))
      return DDERR_NOEXCLUSIVEMODE;
    count = 1 + desc.dwBackBufferCount;
  } else if (mipmaps) {
    uint32_t full = FullChainLevels(desc.dwWidth, desc.dwHeight);
    count = (desc.dwFlags & DDSD_MIPMAPCOUNT) ? desc.dwMipMapCount : full;
    if (!count || count > full)
      return DDERR_INVALIDPARAMS;
    desc.dwFlags |= DDSD_MIPMAPCOUNT;
    desc.dwMipMapCount = count;
  }
  if (!(caps & (DDSCAPS_SYSTEMMEMORY | DDSCAPS_VIDEOMEMORY)))
    caps |= DDSCAPS_VIDEOMEMORY | DDSCAPS_LOCALVIDMEM;
  if (flip)
    caps |= DDSCAPS_FRONTBUFFER;
  if ((caps & DDSCAPS_PRIMARYSURFACE) && !flip)
    caps |= DDSCAPS_VISIBLE;
  desc.ddsCaps.dwCaps = caps;
  desc.dwFlags &= ~DDSD_LPSURFACE;

  auto *root = new DDrawSurface(ddraw, desc, format, nullptr);
  root->chain_.push_back(root);
  DDrawSurface *previous = root;
  for (uint32_t i = 1; i < count; i++) {
    DDSURFACEDESC2 sub = desc;
    if (flip) {
      sub.ddsCaps.dwCaps &= ~(DDSCAPS_PRIMARYSURFACE | DDSCAPS_FRONTBUFFER | DDSCAPS_VISIBLE);
      if (i == 1)
        sub.ddsCaps.dwCaps |= DDSCAPS_BACKBUFFER;
      sub.dwFlags &= ~DDSD_BACKBUFFERCOUNT;
      sub.dwBackBufferCount = 0;
    } else {
      sub.dwWidth = std::max<DWORD>(desc.dwWidth >> i, 1);
      sub.dwHeight = std::max<DWORD>(desc.dwHeight >> i, 1);
      sub.dwMipMapCount = count - i;
      sub.ddsCaps.dwCaps2 |= DDSCAPS2_MIPMAPSUBLEVEL;
    }
    auto *surface = new DDrawSurface(ddraw, sub, format, root);
    root->chain_.push_back(surface);
    previous->next_ = surface;
    previous = surface;
  }

  HRESULT hr = root->createCore();
  if (FAILED(hr)) {
    for (size_t i = root->chain_.size(); i-- > 1;)
      delete root->chain_[i];
    delete root;
    return hr;
  }
  root->refs_ = 1;
  ddraw->surfaceCreated(root);
  desc = root->desc_;
  *ppSurface = root;
  return DD_OK;
}

HRESULT
DDrawSurface::createCore() {
  IDirect3DDevice9 *device = ddraw_->device();
  if (!device)
    return DDERR_NODIRECTDRAWHW;
  // P8 pixels are indices into a ddraw palette: they stay on the CPU and convert when shown
  bool cpu = format_ == D3DFMT_P8;
  bool depth = IsDepthFormat(format_);
  bool block = IsBlockFormat(format_);
  bytes_ = block ? (format_ == D3DFMT_DXT1 ? 8 : 16) : desc_.ddpfPixelFormat.dwRGBBitCount / 8;
  if (depth)
    bytes_ = desc_.ddpfPixelFormat.dwZBufferBitDepth / 8;
  auto failed = [&](HRESULT hr, const char *what) {
    ERR("ddraw: can't create a ", desc_.dwWidth, "x", desc_.dwHeight, " ", what, " in format ", format_, ": ",
        DDrawHResult(hr));
    return DDERR_INVALIDPIXELFORMAT;
  };

  if (desc_.ddsCaps.dwCaps & DDSCAPS_TEXTURE) {
    // one d3d9 texture for the chain, so the device samples every level of it
    UINT levels = UINT(chain_.size());
    D3DPOOL pool = cpu ? D3DPOOL_SYSTEMMEM : D3DPOOL_DEFAULT;
    bool target = !cpu && !block;
    IDirect3DTexture9 *texture = nullptr;
    HRESULT hr = device->CreateTexture(
        desc_.dwWidth, desc_.dwHeight, levels, target ? D3DUSAGE_RENDERTARGET : 0, format_, pool, &texture, nullptr
    );
    if (FAILED(hr) && target) {
      target = false;
      hr = device->CreateTexture(desc_.dwWidth, desc_.dwHeight, levels, 0, format_, pool, &texture, nullptr);
    }
    if (FAILED(hr))
      return failed(hr, "texture");
    for (UINT level = 0; level < levels; level++) {
      IDirect3DSurface9 *surface = nullptr;
      texture->GetSurfaceLevel(level, &surface);
      chain_[level]->core_ = surface;
      surface->Release();
      chain_[level]->gpu_ = !cpu;
      chain_[level]->render_target_ = target;
      chain_[level]->bytes_ = bytes_;
    }
    texture_ = texture;
    texture->Release();
  } else {
    for (auto *s : chain_) {
      IDirect3DSurface9 *surface = nullptr;
      HRESULT hr;
      bool target = false;
      if (depth) {
        hr = device->CreateDepthStencilSurface(
            s->desc_.dwWidth, s->desc_.dwHeight, format_, D3DMULTISAMPLE_NONE, 0, FALSE, &surface, nullptr
        );
      } else if (cpu) {
        hr = device->CreateOffscreenPlainSurface(
            s->desc_.dwWidth, s->desc_.dwHeight, format_, D3DPOOL_SYSTEMMEM, &surface, nullptr
        );
      } else {
        target = !block;
        hr = target ? device->CreateRenderTarget(
                          s->desc_.dwWidth, s->desc_.dwHeight, format_, D3DMULTISAMPLE_NONE, 0, TRUE, &surface, nullptr
                      )
                    : E_FAIL;
        if (FAILED(hr)) {
          target = false;
          hr = device->CreateOffscreenPlainSurface(
              s->desc_.dwWidth, s->desc_.dwHeight, format_, D3DPOOL_DEFAULT, &surface, nullptr
          );
        }
      }
      if (FAILED(hr))
        return failed(hr, depth ? "depth surface" : "surface");
      s->core_ = surface;
      surface->Release();
      s->gpu_ = !cpu;
      s->render_target_ = target;
      s->bytes_ = bytes_;
    }
  }

  for (auto *s : chain_) {
    if (block) {
      s->desc_.dwFlags = (s->desc_.dwFlags & ~DDSD_PITCH) | DDSD_LINEARSIZE;
      s->desc_.dwLinearSize = ((s->desc_.dwWidth + 3) / 4) * bytes_ * ((s->desc_.dwHeight + 3) / 4);
    } else {
      s->desc_.dwFlags = (s->desc_.dwFlags & ~DDSD_LINEARSIZE) | DDSD_PITCH;
      s->desc_.lPitch = LONG((s->desc_.dwWidth * bytes_ + 3) & ~3u);
    }
  }
  return DD_OK;
}

HRESULT
DDrawSurface::lockCore(D3DLOCKED_RECT &locked, DWORD flags) {
  HRESULT hr = core_->LockRect(&locked, nullptr, flags);
  if (FAILED(hr))
    ERR("ddraw: can't lock a surface in format ", format_, ": ", DDrawHResult(hr));
  return hr;
}

IUnknown *
DDrawSurface::iface(int version) {
  addRef();
  switch (version) {
  case 1:
    return &iface1_;
  case 2:
    return &iface2_;
  case 3:
    return &iface3_;
  case 4:
    return &iface4_;
  default:
    return &iface7_;
  }
}

ULONG
DDrawSurface::addRef() {
  return ++root_->refs_;
}

ULONG
DDrawSurface::release() {
  DDrawSurface *root = root_;
  ULONG refs = --root->refs_;
  if (!refs) {
    for (size_t i = root->chain_.size(); i-- > 1;)
      delete root->chain_[i];
    delete root;
  }
  return refs;
}

HRESULT
DDrawSurface::queryInterface(REFIID riid, void **ppvObject) {
  if (!ppvObject)
    return E_POINTER;
  *ppvObject = nullptr;
  if (riid == __uuidof(IDirectDrawSurface7))
    *ppvObject = iface(7);
  else if (riid == __uuidof(IDirectDrawSurface4))
    *ppvObject = iface(4);
  else if (riid == __uuidof(IDirectDrawSurface3))
    *ppvObject = iface(3);
  else if (riid == __uuidof(IDirectDrawSurface2))
    *ppvObject = iface(2);
  else if (riid == __uuidof(IDirectDrawSurface) || riid == __uuidof(IUnknown))
    *ppvObject = iface(1);
  if (*ppvObject)
    return S_OK;
  WARN("ddraw: surface QueryInterface for an unknown interface ", str::format(riid));
  return E_NOINTERFACE;
}

DDrawSurface *
DDrawSurface::front() {
  if (!(root_->desc_.ddsCaps.dwCaps & DDSCAPS_FLIP))
    return this;
  return root_;
}

const DDCOLORKEY *
DDrawSurface::srcColorKey() const {
  return (key_set_ & DDCKEY_SRCBLT) ? &keys_[KeyIndex(DDCKEY_SRCBLT)] : nullptr;
}

void
DDrawSurface::contentChanged() {
  content_serial_++;
  uniqueness_++;
}

void
DDrawSurface::written() {
  if (isPrimary() && (desc_.ddsCaps.dwCaps & (DDSCAPS_FRONTBUFFER | DDSCAPS_VISIBLE)))
    ddraw_->presentPrimary();
}

HRESULT
DDrawSurface::getDesc(DDSURFACEDESC2 &out) {
  out = desc_;
  out.ddckCKDestBlt = keys_[0];
  out.ddckCKDestOverlay = keys_[1];
  out.ddckCKSrcBlt = keys_[2];
  out.ddckCKSrcOverlay = keys_[3];
  return DD_OK;
}

HRESULT
DDrawSurface::lock(const RECT *rect, DDSURFACEDESC2 &out, DWORD flags) {
  if (locked_ || dc_)
    return DDERR_SURFACEBUSY;
  if (rect && !RectInside(*rect, desc_.dwWidth, desc_.dwHeight))
    return DDERR_INVALIDPARAMS;
  D3DLOCKED_RECT locked;
  DWORD d3d_flags = (flags & DDLOCK_READONLY) ? D3DLOCK_READONLY : 0;
  HRESULT hr = core_->LockRect(&locked, rect, d3d_flags);
  if (FAILED(hr)) {
    ERR("ddraw: can't lock a surface in format ", format_, ": ", hr);
    return DDERR_GENERIC;
  }
  getDesc(out);
  out.dwFlags |= DDSD_LPSURFACE;
  out.lpSurface = locked.pBits;
  if (!IsBlockFormat(format_))
    out.lPitch = locked.Pitch;
  locked_ = true;
  lock_rect_ = rect ? *rect : RECT{0, 0, LONG(desc_.dwWidth), LONG(desc_.dwHeight)};
  return DD_OK;
}

HRESULT
DDrawSurface::unlock(const RECT *rect) {
  if (!locked_)
    return DDERR_NOTLOCKED;
  core_->UnlockRect();
  locked_ = false;
  contentChanged();
  written();
  return DD_OK;
}

HRESULT
DDrawSurface::fill(const RECT &rect, DWORD flags, const DDBLTFX &fx) {
  if (flags & DDBLT_DEPTHFILL) {
    if (!IsDepthFormat(format_))
      return DDERR_INVALIDPARAMS;
    DWORD mask = desc_.ddpfPixelFormat.dwZBitMask;
    DWORD shift = 0;
    while (mask && !((mask >> shift) & 1))
      shift++;
    double max = mask ? double(mask >> shift) : 65535.0;
    float z = float(double(fx.dwFillDepth) / max);
    return ddraw_->fillDepth(core_.ptr(), rect, std::clamp(z, 0.0f, 1.0f)) == D3D_OK ? DD_OK : DDERR_GENERIC;
  }
  DWORD value = fx.dwFillColor;
  if (gpu_ && (render_target_ || !(desc_.ddsCaps.dwCaps & DDSCAPS_TEXTURE)) && !IsBlockFormat(format_)) {
    D3DCOLOR color = ColorFromPixel(desc_.ddpfPixelFormat, value);
    return ddraw_->device()->ColorFill(core_.ptr(), &rect, color) == D3D_OK ? DD_OK : DDERR_GENERIC;
  }
  D3DLOCKED_RECT locked;
  if (FAILED(lockCore(locked, 0)))
    return DDERR_GENERIC;
  auto *data = static_cast<uint8_t *>(locked.pBits);
  for (LONG y = rect.top; y < rect.bottom; y++) {
    uint8_t *row = data + size_t(y) * locked.Pitch + size_t(rect.left) * bytes_;
    for (LONG x = rect.left; x < rect.right; x++, row += bytes_)
      WritePixel(row, bytes_, value);
  }
  core_->UnlockRect();
  return DD_OK;
}

HRESULT
DDrawSurface::bltCpu(
    const RECT &dst_rect, DDrawSurface *src, const RECT &src_rect, DWORD flags, const DDBLTFX *fx
) {
  if (src->format_ != format_ || IsBlockFormat(format_) || IsDepthFormat(format_)) {
    ERR("ddraw: a blit from format ", src->format_, " to ", format_, " with keys or effects isn't handled");
    return DDERR_UNSUPPORTED;
  }
  D3DLOCKED_RECT dst_locked, src_locked;
  if (FAILED(lockCore(dst_locked, 0)))
    return DDERR_GENERIC;
  if (src == this) {
    src_locked = dst_locked;
  } else if (FAILED(src->lockCore(src_locked, D3DLOCK_READONLY))) {
    core_->UnlockRect();
    return DDERR_GENERIC;
  }
  auto *dst_data = static_cast<uint8_t *>(dst_locked.pBits);
  auto *src_data = static_cast<const uint8_t *>(src_locked.pBits);
  uint32_t dst_pitch = uint32_t(dst_locked.Pitch), src_pitch = uint32_t(src_locked.Pitch);
  uint32_t bytes = bytes_;
  LONG sw = src_rect.right - src_rect.left, sh = src_rect.bottom - src_rect.top;
  LONG dw = dst_rect.right - dst_rect.left, dh = dst_rect.bottom - dst_rect.top;

  // a blit within one surface reads a copy of its source rectangle
  std::vector<uint8_t> copy;
  const uint8_t *from = src_data + size_t(src_rect.top) * src_pitch + size_t(src_rect.left) * bytes;
  uint32_t from_pitch = src_pitch;
  if (src == this) {
    from_pitch = uint32_t(sw) * bytes;
    copy.resize(size_t(from_pitch) * sh);
    for (LONG y = 0; y < sh; y++)
      std::memcpy(copy.data() + size_t(y) * from_pitch, from + size_t(y) * src_pitch, from_pitch);
    from = copy.data();
  }

  const DDCOLORKEY *src_key = nullptr, *dst_key = nullptr;
  if (flags & DDBLT_KEYSRCOVERRIDE)
    src_key = &fx->ddckSrcColorkey;
  else if (flags & DDBLT_KEYSRC)
    src_key = src->srcColorKey();
  if (flags & DDBLT_KEYDESTOVERRIDE)
    dst_key = &fx->ddckDestColorkey;
  else if ((flags & DDBLT_KEYDEST) && (key_set_ & DDCKEY_DESTBLT))
    dst_key = &keys_[KeyIndex(DDCKEY_DESTBLT)];
  DWORD fx_flags = (flags & DDBLT_DDFX) && fx ? fx->dwDDFX : 0;
  bool mirror_x = fx_flags & DDBLTFX_MIRRORLEFTRIGHT;
  bool mirror_y = fx_flags & DDBLTFX_MIRRORUPDOWN;
  DWORD mask = bytes >= 4 ? 0xffffffffu : ((1u << (bytes * 8)) - 1);

  for (LONG y = 0; y < dh; y++) {
    LONG sy = LONG(int64_t(y) * sh / dh);
    if (mirror_y)
      sy = sh - 1 - sy;
    const uint8_t *src_row = from + size_t(sy) * from_pitch;
    uint8_t *dst_row = dst_data + size_t(dst_rect.top + y) * dst_pitch + size_t(dst_rect.left) * bytes;
    if (!src_key && !dst_key && !mirror_x && sw == dw) {
      std::memcpy(dst_row, src_row, size_t(dw) * bytes);
      continue;
    }
    for (LONG x = 0; x < dw; x++) {
      LONG sx = LONG(int64_t(x) * sw / dw);
      if (mirror_x)
        sx = sw - 1 - sx;
      DWORD pixel = ReadPixel(src_row + size_t(sx) * bytes, bytes) & mask;
      if (src_key && pixel >= (src_key->dwColorSpaceLowValue & mask) &&
          pixel <= (src_key->dwColorSpaceHighValue & mask))
        continue;
      if (dst_key) {
        DWORD under = ReadPixel(dst_row + size_t(x) * bytes, bytes) & mask;
        if (under < (dst_key->dwColorSpaceLowValue & mask) || under > (dst_key->dwColorSpaceHighValue & mask))
          continue;
      }
      WritePixel(dst_row + size_t(x) * bytes, bytes, pixel);
    }
  }
  if (src != this)
    src->core_->UnlockRect();
  core_->UnlockRect();
  return DD_OK;
}

HRESULT
DDrawSurface::blt(const RECT *dst_rect_in, DDrawSurface *src, const RECT *src_rect_in, DWORD flags, const DDBLTFX *fx) {
  if (locked_ || dc_ || (src && (src->locked_ || src->dc_)))
    return DDERR_SURFACEBUSY;
  if ((flags & (DDBLT_COLORFILL | DDBLT_DEPTHFILL | DDBLT_ROP | DDBLT_DDFX)) && !fx)
    return DDERR_INVALIDPARAMS;
  RECT dst_rect = dst_rect_in ? *dst_rect_in : RECT{0, 0, LONG(desc_.dwWidth), LONG(desc_.dwHeight)};
  RECT src_rect = {};
  if (src)
    src_rect = src_rect_in ? *src_rect_in : RECT{0, 0, LONG(src->desc_.dwWidth), LONG(src->desc_.dwHeight)};

  // a clipped primary takes only what falls inside its clipper's region
  if (clipper_) {
    if (HRGN region = clipper_->region()) {
      RECT box;
      GetRgnBox(region, &box);
      DeleteObject(region);
      RECT clipped;
      if (!IntersectRect(&clipped, &dst_rect, &box))
        return DD_OK;
      if (src && !EqualRect(&clipped, &dst_rect)) {
        LONG dw = dst_rect.right - dst_rect.left, dh = dst_rect.bottom - dst_rect.top;
        LONG sw = src_rect.right - src_rect.left, sh = src_rect.bottom - src_rect.top;
        src_rect = {src_rect.left + (clipped.left - dst_rect.left) * sw / dw,
                    src_rect.top + (clipped.top - dst_rect.top) * sh / dh,
                    src_rect.left + (clipped.right - dst_rect.left) * sw / dw,
                    src_rect.top + (clipped.bottom - dst_rect.top) * sh / dh};
      }
      dst_rect = clipped;
    }
  }
  RECT bounds = {0, 0, LONG(desc_.dwWidth), LONG(desc_.dwHeight)};
  if (isPrimary()) {
    RECT on_screen;
    if (!IntersectRect(&on_screen, &dst_rect, &bounds))
      return DD_OK;
    dst_rect = on_screen;
  }
  if (!RectInside(dst_rect, desc_.dwWidth, desc_.dwHeight) ||
      (src && !RectInside(src_rect, src->desc_.dwWidth, src->desc_.dwHeight))) {
    WARN("ddraw: Blt rectangle outside its surface: to ", dst_rect.left, ",", dst_rect.top, "-", dst_rect.right, ",",
         dst_rect.bottom, " of ", desc_.dwWidth, "x", desc_.dwHeight, " from ", src_rect.left, ",", src_rect.top, "-",
         src_rect.right, ",", src_rect.bottom, " of ", src ? src->desc_.dwWidth : 0, "x",
         src ? src->desc_.dwHeight : 0, clipper_ ? ", clipped" : "");
    return DDERR_INVALIDRECT;
  }

  HRESULT hr;
  DDBLTFX fill_fx = {};
  if (flags & DDBLT_COLORFILL) {
    hr = fill(dst_rect, DDBLT_COLORFILL, *fx);
  } else if (flags & DDBLT_DEPTHFILL) {
    hr = fill(dst_rect, DDBLT_DEPTHFILL, *fx);
  } else if ((flags & DDBLT_ROP) && fx->dwROP != SRCCOPY) {
    if (fx->dwROP != BLACKNESS && fx->dwROP != WHITENESS) {
      ERR("ddraw: raster operation ", fx->dwROP, " isn't handled");
      return DDERR_NORASTEROPHW;
    }
    fill_fx.dwFillColor = fx->dwROP == BLACKNESS ? 0 : 0xffffffffu;
    hr = fill(dst_rect, DDBLT_COLORFILL, fill_fx);
  } else {
    if (!src)
      return DDERR_INVALIDPARAMS;
    bool keys = (flags & (DDBLT_KEYSRCOVERRIDE | DDBLT_KEYDESTOVERRIDE | DDBLT_KEYDEST)) ||
                ((flags & DDBLT_KEYSRC) && src->srcColorKey());
    bool effects = (flags & DDBLT_DDFX) && (fx->dwDDFX & (DDBLTFX_MIRRORLEFTRIGHT | DDBLTFX_MIRRORUPDOWN));
    bool gpu = src->gpu_ && render_target_ && src != this && !keys && !effects &&
               format_ != D3DFMT_P8 && src->format_ != D3DFMT_P8 && !IsDepthFormat(format_);
    // d3d9 converts formats on some StretchRects only; the CPU copies the rest within one format
    if (gpu && SUCCEEDED(ddraw_->device()->StretchRect(
                   src->core_.ptr(), &src_rect, core_.ptr(), &dst_rect, D3DTEXF_POINT
               )))
      hr = DD_OK;
    else
      hr = bltCpu(dst_rect, src, src_rect, flags, fx);
  }
  if (FAILED(hr))
    return hr;
  contentChanged();
  written();
  return DD_OK;
}

HRESULT
DDrawSurface::bltFast(DWORD x, DWORD y, DDrawSurface *src, const RECT *src_rect_in, DWORD trans) {
  if (!src)
    return DDERR_INVALIDPARAMS;
  if (clipper_)
    return DDERR_BLTFASTCANTCLIP;
  RECT src_rect = src_rect_in ? *src_rect_in : RECT{0, 0, LONG(src->desc_.dwWidth), LONG(src->desc_.dwHeight)};
  RECT dst_rect = {LONG(x), LONG(y), LONG(x) + (src_rect.right - src_rect.left),
                   LONG(y) + (src_rect.bottom - src_rect.top)};
  DWORD flags = 0;
  if (trans & DDBLTFAST_SRCCOLORKEY)
    flags |= DDBLT_KEYSRC;
  if (trans & DDBLTFAST_DESTCOLORKEY)
    flags |= DDBLT_KEYDEST;
  if (!RectInside(dst_rect, desc_.dwWidth, desc_.dwHeight))
    return DDERR_INVALIDRECT;
  return blt(&dst_rect, src, &src_rect, flags, nullptr);
}

HRESULT
DDrawSurface::flip(DDrawSurface *target, DWORD flags) {
  if (!(desc_.ddsCaps.dwCaps & DDSCAPS_FRONTBUFFER) || root_ != this)
    return DDERR_NOTFLIPPABLE;
  for (auto *s : chain_) {
    if (s->locked_ || s->dc_)
      return DDERR_SURFACEBUSY;
  }
  if (target && target->root_ != this)
    return DDERR_INVALIDPARAMS;
  // the front takes the next buffer's pixels, each back buffer the one after it, the last the front's
  size_t steps = 1;
  if (target) {
    auto at = std::find(chain_.begin(), chain_.end(), target);
    steps = size_t(at - chain_.begin());
    if (!steps)
      return DDERR_INVALIDPARAMS;
  }
  for (size_t step = 0; step < steps; step++) {
    Com<IDirect3DSurface9> front = chain_[0]->core_;
    for (size_t i = 0; i + 1 < chain_.size(); i++)
      chain_[i]->core_ = chain_[i + 1]->core_;
    chain_.back()->core_ = front;
  }
  for (auto *s : chain_)
    s->contentChanged();
  if (isPrimary())
    ddraw_->presentPrimary();
  return DD_OK;
}

DDrawSurface *
DDrawSurface::depthAttached() const {
  for (auto *s : attached_) {
    if (s->desc_.ddsCaps.dwCaps & DDSCAPS_ZBUFFER)
      return s;
  }
  return nullptr;
}

HRESULT
DDrawSurface::getAttached(const DDSCAPS2 &caps, int version, void **out) {
  if (!out)
    return DDERR_INVALIDPARAMS;
  *out = nullptr;
  auto matches = [&](DDrawSurface *s) {
    const auto &have = s->desc_.ddsCaps;
    return (have.dwCaps & caps.dwCaps) == caps.dwCaps && (have.dwCaps2 & caps.dwCaps2) == caps.dwCaps2;
  };
  // the last back buffer of a flip chain leads round to the front
  DDrawSurface *next = next_;
  if (!next && (desc_.ddsCaps.dwCaps & DDSCAPS_FLIP) && root_ != this)
    next = root_;
  if (next && matches(next)) {
    *out = next->iface(version);
    return DD_OK;
  }
  for (auto *s : attached_) {
    if (matches(s)) {
      *out = s->iface(version);
      return DD_OK;
    }
  }
  return DDERR_NOTFOUND;
}

HRESULT
DDrawSurface::enumAttached(int version, void *context, void *callback) {
  if (!callback)
    return DDERR_INVALIDPARAMS;
  std::vector<DDrawSurface *> list;
  if (next_)
    list.push_back(next_);
  list.insert(list.end(), attached_.begin(), attached_.end());
  for (auto *s : list) {
    DDSURFACEDESC2 desc2;
    s->getDesc(desc2);
    HRESULT result;
    if (version >= 4) {
      result = reinterpret_cast<LPDDENUMSURFACESCALLBACK7>(callback)(
          static_cast<IDirectDrawSurface7 *>(static_cast<void *>(s->iface(version))), &desc2, context
      );
    } else {
      DDSURFACEDESC desc;
      DDrawDesc2ToDesc(desc2, desc);
      result = reinterpret_cast<LPDDENUMSURFACESCALLBACK>(callback)(
          static_cast<IDirectDrawSurface *>(static_cast<void *>(s->iface(version))), &desc, context
      );
    }
    if (result == DDENUMRET_CANCEL)
      break;
  }
  return DD_OK;
}

HRESULT
DDrawSurface::addAttached(DDrawSurface *surface) {
  if (!surface || surface == this)
    return DDERR_INVALIDPARAMS;
  if (std::find(attached_.begin(), attached_.end(), surface) != attached_.end() || surface->root_ == root_)
    return DDERR_SURFACEALREADYATTACHED;
  surface->addRef();
  attached_.push_back(surface);
  return DD_OK;
}

HRESULT
DDrawSurface::deleteAttached(DWORD flags, DDrawSurface *surface) {
  auto it = std::find(attached_.begin(), attached_.end(), surface);
  if (it == attached_.end())
    return DDERR_SURFACENOTATTACHED;
  attached_.erase(it);
  surface->release();
  return DD_OK;
}

HRESULT
DDrawSurface::getCaps(DDSCAPS2 &caps) {
  caps = desc_.ddsCaps;
  return DD_OK;
}

HRESULT
DDrawSurface::getDC(HDC *dc) {
  if (!dc)
    return DDERR_INVALIDPARAMS;
  *dc = nullptr;
  if (locked_ || dc_)
    return DDERR_DCALREADYCREATED;
  if (FAILED(core_->GetDC(dc))) {
    ERR("ddraw: GetDC on a surface in format ", format_, " isn't handled");
    return DDERR_CANTCREATEDC;
  }
  dc_ = true;
  std::lock_guard lock(g_dc_lock);
  g_dc_surfaces[*dc] = this;
  return DD_OK;
}

HRESULT
DDrawSurface::releaseDC(HDC dc) {
  if (!dc_)
    return DDERR_NODC;
  if (FAILED(core_->ReleaseDC(dc)))
    return DDERR_INVALIDPARAMS;
  dc_ = false;
  {
    std::lock_guard lock(g_dc_lock);
    g_dc_surfaces.erase(dc);
  }
  contentChanged();
  written();
  return DD_OK;
}

HRESULT
DDrawSurface::setColorKey(DWORD flags, const DDCOLORKEY *key) {
  int index = KeyIndex(flags & ~DDCKEY_COLORSPACE);
  if (index < 0)
    return DDERR_INVALIDPARAMS;
  DWORD which = flags & ~DDCKEY_COLORSPACE;
  if (!key) {
    key_set_ &= ~which;
    desc_.dwFlags &= ~kKeyDescFlags[index];
    return DD_OK;
  }
  keys_[index] = *key;
  if (!(flags & DDCKEY_COLORSPACE))
    keys_[index].dwColorSpaceHighValue = key->dwColorSpaceLowValue;
  key_set_ |= which;
  desc_.dwFlags |= kKeyDescFlags[index];
  contentChanged();
  return DD_OK;
}

HRESULT
DDrawSurface::getColorKey(DWORD flags, DDCOLORKEY *key) {
  int index = KeyIndex(flags);
  if (index < 0 || !key)
    return DDERR_INVALIDPARAMS;
  if (!(key_set_ & flags))
    return DDERR_NOCOLORKEY;
  *key = keys_[index];
  return DD_OK;
}

HRESULT
DDrawSurface::setPalette(IDirectDrawPalette *palette) {
  if (palette_ && isPrimary())
    palette_->setOnPrimary(false);
  palette_ = static_cast<DDrawPalette *>(palette);
  if (palette_ && isPrimary()) {
    palette_->setOnPrimary(true);
    ddraw_->presentPrimary();
  }
  contentChanged();
  return DD_OK;
}

HRESULT
DDrawSurface::getPalette(IDirectDrawPalette **palette) {
  if (!palette)
    return DDERR_INVALIDPARAMS;
  *palette = palette_.ref();
  return palette_ ? DD_OK : DDERR_NOPALETTEATTACHED;
}

HRESULT
DDrawSurface::setClipper(IDirectDrawClipper *clipper) {
  clipper_ = static_cast<DDrawClipper *>(clipper);
  return DD_OK;
}

HRESULT
DDrawSurface::getClipper(IDirectDrawClipper **clipper) {
  if (!clipper)
    return DDERR_INVALIDPARAMS;
  *clipper = clipper_.ref();
  return clipper_ ? DD_OK : DDERR_NOCLIPPERATTACHED;
}

HRESULT
DDrawSurface::getPixelFormat(DDPIXELFORMAT *format) {
  if (!format)
    return DDERR_INVALIDPARAMS;
  *format = desc_.ddpfPixelFormat;
  return DD_OK;
}

HRESULT
DDrawSurface::getDDInterface(int version, void **out) {
  if (!out)
    return DDERR_INVALIDPARAMS;
  REFIID iid = version == 7 ? __uuidof(IDirectDraw7) : version == 4 ? __uuidof(IDirectDraw4) : __uuidof(IDirectDraw);
  return static_cast<IDirectDraw7 *>(ddraw_)->QueryInterface(iid, out);
}

HRESULT
DDrawSurface::setPrivateData(REFGUID tag, const void *data, DWORD size, DWORD flags) {
  freePrivateData(tag);
  std::vector<uint8_t> stored;
  if (flags & DDSPD_IUNKNOWNPOINTER) {
    if (size != sizeof(IUnknown *) || !data)
      return DDERR_INVALIDPARAMS;
    IUnknown *object = *static_cast<IUnknown *const *>(data);
    object->AddRef();
    // the pointer, then a marker byte saying it holds a reference
    stored.resize(sizeof(IUnknown *) + 1);
    std::memcpy(stored.data(), &object, sizeof(object));
    stored.back() = 1;
  } else {
    stored.resize(size + 1);
    if (size)
      std::memcpy(stored.data(), data, size);
    stored.back() = 0;
  }
  private_data_[tag] = std::move(stored);
  return DD_OK;
}

HRESULT
DDrawSurface::getPrivateData(REFGUID tag, void *data, DWORD *size) {
  if (!size)
    return DDERR_INVALIDPARAMS;
  auto it = private_data_.find(tag);
  if (it == private_data_.end())
    return DDERR_NOTFOUND;
  DWORD have = DWORD(it->second.size() - 1);
  if (*size < have || !data) {
    *size = have;
    return DDERR_MOREDATA;
  }
  std::memcpy(data, it->second.data(), have);
  *size = have;
  return DD_OK;
}

HRESULT
DDrawSurface::freePrivateData(REFGUID tag) {
  auto it = private_data_.find(tag);
  if (it == private_data_.end())
    return DDERR_NOTFOUND;
  if (it->second.size() == sizeof(IUnknown *) + 1 && it->second.back() == 1)
    (*reinterpret_cast<IUnknown **>(it->second.data()))->Release();
  private_data_.erase(it);
  return DD_OK;
}

HRESULT
DDrawSurfaceFromDC(HDC hdc, IDirectDrawSurface4 **ppSurface) {
  if (!ppSurface)
    return E_INVALIDARG;
  *ppSurface = nullptr;
  std::lock_guard lock(g_dc_lock);
  auto it = g_dc_surfaces.find(hdc);
  if (it == g_dc_surfaces.end())
    return DDERR_NOTFOUND;
  *ppSurface = static_cast<IDirectDrawSurface4 *>(static_cast<void *>(it->second->iface(4)));
  return DD_OK;
}

} // namespace dxvk
