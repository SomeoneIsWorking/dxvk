#pragma once

#include "ddraw_include.h"
#include "../util/com/com_pointer.h"
#include <atomic>
#include <map>
#include <vector>

namespace dxvk {

class DDrawInterface;
class DDrawSurface;
class DDrawPalette;
class DDrawClipper;

// What each interface version takes: its interface, surface description and caps types.
template <int V> struct DDrawSurfaceTraits;
template <> struct DDrawSurfaceTraits<1> {
  using Iface = IDirectDrawSurface;
  using Desc = DDSURFACEDESC;
  using Caps = DDSCAPS;
  using EnumCallback = LPDDENUMSURFACESCALLBACK;
  using UnlockArg = LPVOID;
};
template <> struct DDrawSurfaceTraits<2> {
  using Iface = IDirectDrawSurface2;
  using Desc = DDSURFACEDESC;
  using Caps = DDSCAPS;
  using EnumCallback = LPDDENUMSURFACESCALLBACK;
  using UnlockArg = LPVOID;
};
template <> struct DDrawSurfaceTraits<3> {
  using Iface = IDirectDrawSurface3;
  using Desc = DDSURFACEDESC;
  using Caps = DDSCAPS;
  using EnumCallback = LPDDENUMSURFACESCALLBACK;
  using UnlockArg = LPVOID;
};
template <> struct DDrawSurfaceTraits<4> {
  using Iface = IDirectDrawSurface4;
  using Desc = DDSURFACEDESC2;
  using Caps = DDSCAPS2;
  using EnumCallback = LPDDENUMSURFACESCALLBACK2;
  using UnlockArg = LPRECT;
};
template <> struct DDrawSurfaceTraits<7> {
  using Iface = IDirectDrawSurface7;
  using Desc = DDSURFACEDESC2;
  using Caps = DDSCAPS2;
  using EnumCallback = LPDDENUMSURFACESCALLBACK7;
  using UnlockArg = LPRECT;
};

/*
 * One version's interface on a surface: every method forwards to the surface, turning the
 * version's pointers and descriptions into the surface's own. Methods a version lacks are
 * plain members nobody calls.
 */
template <int V> class DDrawSurfaceIface final : public DDrawSurfaceTraits<V>::Iface {
public:
  using Traits = DDrawSurfaceTraits<V>;
  using Iface = typename Traits::Iface;
  using Desc = typename Traits::Desc;
  using Caps = typename Traits::Caps;

  explicit DDrawSurfaceIface(DDrawSurface *surface) : surface_(surface) {}

  DDrawSurface *
  surface() const {
    return surface_;
  }

  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppvObject);
  ULONG STDMETHODCALLTYPE AddRef();
  ULONG STDMETHODCALLTYPE Release();
  HRESULT STDMETHODCALLTYPE AddAttachedSurface(Iface *lpDDSAttachedSurface);
  HRESULT STDMETHODCALLTYPE AddOverlayDirtyRect(LPRECT lpRect);
  HRESULT STDMETHODCALLTYPE
  Blt(LPRECT lpDestRect, Iface *lpDDSrcSurface, LPRECT lpSrcRect, DWORD dwFlags, LPDDBLTFX lpDDBltFx);
  HRESULT STDMETHODCALLTYPE BltBatch(LPDDBLTBATCH lpDDBltBatch, DWORD dwCount, DWORD dwFlags);
  HRESULT STDMETHODCALLTYPE BltFast(DWORD dwX, DWORD dwY, Iface *lpDDSrcSurface, LPRECT lpSrcRect, DWORD dwTrans);
  HRESULT STDMETHODCALLTYPE DeleteAttachedSurface(DWORD dwFlags, Iface *lpDDSAttachedSurface);
  HRESULT STDMETHODCALLTYPE EnumAttachedSurfaces(LPVOID lpContext, typename Traits::EnumCallback lpEnumSurfacesCallback);
  HRESULT STDMETHODCALLTYPE
  EnumOverlayZOrders(DWORD dwFlags, LPVOID lpContext, typename Traits::EnumCallback lpfnCallback);
  HRESULT STDMETHODCALLTYPE Flip(Iface *lpDDSurfaceTargetOverride, DWORD dwFlags);
  HRESULT STDMETHODCALLTYPE GetAttachedSurface(Caps *lpDDSCaps, Iface **lplpDDAttachedSurface);
  HRESULT STDMETHODCALLTYPE GetBltStatus(DWORD dwFlags);
  HRESULT STDMETHODCALLTYPE GetCaps(Caps *lpDDSCaps);
  HRESULT STDMETHODCALLTYPE GetClipper(LPDIRECTDRAWCLIPPER *lplpDDClipper);
  HRESULT STDMETHODCALLTYPE GetColorKey(DWORD dwFlags, LPDDCOLORKEY lpDDColorKey);
  HRESULT STDMETHODCALLTYPE GetDC(HDC *lphDC);
  HRESULT STDMETHODCALLTYPE GetFlipStatus(DWORD dwFlags);
  HRESULT STDMETHODCALLTYPE GetOverlayPosition(LPLONG lplX, LPLONG lplY);
  HRESULT STDMETHODCALLTYPE GetPalette(LPDIRECTDRAWPALETTE *lplpDDPalette);
  HRESULT STDMETHODCALLTYPE GetPixelFormat(LPDDPIXELFORMAT lpDDPixelFormat);
  HRESULT STDMETHODCALLTYPE GetSurfaceDesc(Desc *lpDDSurfaceDesc);
  HRESULT STDMETHODCALLTYPE Initialize(LPDIRECTDRAW lpDD, Desc *lpDDSurfaceDesc);
  HRESULT STDMETHODCALLTYPE IsLost();
  HRESULT STDMETHODCALLTYPE Lock(LPRECT lpDestRect, Desc *lpDDSurfaceDesc, DWORD dwFlags, HANDLE hEvent);
  HRESULT STDMETHODCALLTYPE ReleaseDC(HDC hDC);
  HRESULT STDMETHODCALLTYPE Restore();
  HRESULT STDMETHODCALLTYPE SetClipper(LPDIRECTDRAWCLIPPER lpDDClipper);
  HRESULT STDMETHODCALLTYPE SetColorKey(DWORD dwFlags, LPDDCOLORKEY lpDDColorKey);
  HRESULT STDMETHODCALLTYPE SetOverlayPosition(LONG lX, LONG lY);
  HRESULT STDMETHODCALLTYPE SetPalette(LPDIRECTDRAWPALETTE lpDDPalette);
  HRESULT STDMETHODCALLTYPE Unlock(typename Traits::UnlockArg lpSurfaceData);
  HRESULT STDMETHODCALLTYPE UpdateOverlay(
      LPRECT lpSrcRect, Iface *lpDDDestSurface, LPRECT lpDestRect, DWORD dwFlags, LPDDOVERLAYFX lpDDOverlayFx
  );
  HRESULT STDMETHODCALLTYPE UpdateOverlayDisplay(DWORD dwFlags);
  HRESULT STDMETHODCALLTYPE UpdateOverlayZOrder(DWORD dwFlags, Iface *lpDDSReference);
  /* 2 and later */
  HRESULT STDMETHODCALLTYPE GetDDInterface(LPVOID *lplpDD);
  HRESULT STDMETHODCALLTYPE PageLock(DWORD dwFlags);
  HRESULT STDMETHODCALLTYPE PageUnlock(DWORD dwFlags);
  /* 3 and later */
  HRESULT STDMETHODCALLTYPE SetSurfaceDesc(Desc *lpDDSD, DWORD dwFlags);
  /* 4 and later */
  HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID tag, LPVOID pData, DWORD cbSize, DWORD dwFlags);
  HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID tag, LPVOID pBuffer, LPDWORD pcbBufferSize);
  HRESULT STDMETHODCALLTYPE FreePrivateData(REFGUID tag);
  HRESULT STDMETHODCALLTYPE GetUniquenessValue(LPDWORD pValue);
  HRESULT STDMETHODCALLTYPE ChangeUniquenessValue();
  /* 7 */
  HRESULT STDMETHODCALLTYPE SetPriority(DWORD prio);
  HRESULT STDMETHODCALLTYPE GetPriority(LPDWORD prio);
  HRESULT STDMETHODCALLTYPE SetLOD(DWORD lod);
  HRESULT STDMETHODCALLTYPE GetLOD(LPDWORD lod);

private:
  DDrawSurface *surface_;
};

/*
 * A DirectDraw surface on a d3d9 core surface. The surfaces made by one CreateSurface call (a flip
 * chain, a mipmap chain) live and die together: their references count on the first one. Flip
 * swaps the core surfaces along the chain, so a surface's pixels may move to another core surface;
 * `core()` is always the current one.
 */
class DDrawSurface {
public:
  // Makes the surfaces `desc` asks for and returns the first. `desc` is completed in place.
  static HRESULT create(DDrawInterface *ddraw, DDSURFACEDESC2 &desc, DDrawSurface **ppSurface);

  ~DDrawSurface();

  // The interface of `version` (1, 2, 3, 4 or 7), with a reference.
  IUnknown *iface(int version);
  template <int V>
  static DDrawSurface *
  from(typename DDrawSurfaceTraits<V>::Iface *iface) {
    return iface ? static_cast<DDrawSurfaceIface<V> *>(iface)->surface() : nullptr;
  }

  ULONG addRef();
  ULONG release();
  HRESULT queryInterface(REFIID riid, void **ppvObject);

  DDrawInterface *
  ddraw() const {
    return ddraw_;
  }
  const DDSURFACEDESC2 &
  desc() const {
    return desc_;
  }
  D3DFORMAT
  format() const {
    return format_;
  }
  IDirect3DSurface9 *
  core() const {
    return core_.ptr();
  }
  // The core texture of a DDSCAPS_TEXTURE chain, on its top level; null otherwise.
  IDirect3DBaseTexture9 *
  coreTexture() const {
    return root_ == this ? texture_.ptr() : nullptr;
  }
  // The next level of a mipmap chain, or null.
  DDrawSurface *
  nextLevel() const {
    return (desc_.ddsCaps.dwCaps & DDSCAPS_MIPMAP) ? next_ : nullptr;
  }
  // The z-buffer attached with AddAttachedSurface, or null.
  DDrawSurface *depthAttached() const;
  bool
  isPrimary() const {
    return desc_.ddsCaps.dwCaps & DDSCAPS_PRIMARYSURFACE;
  }
  // The front of the flip chain this surface is in, or this surface.
  DDrawSurface *front();
  DDrawClipper *
  clipper() const {
    return clipper_.ptr();
  }
  DDrawPalette *
  palette() const {
    return palette_.ptr();
  }
  // The DDCKEY_SRCBLT colour key, if set.
  const DDCOLORKEY *srcColorKey() const;

  // Bumped whenever the pixels change; IDirect3DTexture and the device use it.
  uint64_t
  contentSerial() const {
    return content_serial_;
  }
  void contentChanged();

  HRESULT getDesc(DDSURFACEDESC2 &out);
  HRESULT lock(const RECT *rect, DDSURFACEDESC2 &out, DWORD flags);
  HRESULT unlock(const RECT *rect);
  HRESULT blt(const RECT *dst_rect, DDrawSurface *src, const RECT *src_rect, DWORD flags, const DDBLTFX *fx);
  HRESULT bltFast(DWORD x, DWORD y, DDrawSurface *src, const RECT *src_rect, DWORD trans);
  HRESULT flip(DDrawSurface *target, DWORD flags);
  HRESULT getAttached(const DDSCAPS2 &caps, int version, void **out);
  HRESULT enumAttached(int version, void *context, void *callback);
  HRESULT addAttached(DDrawSurface *surface);
  HRESULT deleteAttached(DWORD flags, DDrawSurface *surface);
  HRESULT getCaps(DDSCAPS2 &caps);
  HRESULT getDC(HDC *dc);
  HRESULT releaseDC(HDC dc);
  HRESULT setColorKey(DWORD flags, const DDCOLORKEY *key);
  HRESULT getColorKey(DWORD flags, DDCOLORKEY *key);
  HRESULT setPalette(IDirectDrawPalette *palette);
  HRESULT getPalette(IDirectDrawPalette **palette);
  HRESULT setClipper(IDirectDrawClipper *clipper);
  HRESULT getClipper(IDirectDrawClipper **clipper);
  HRESULT getPixelFormat(DDPIXELFORMAT *format);
  HRESULT getDDInterface(int version, void **out);
  HRESULT setPrivateData(REFGUID tag, const void *data, DWORD size, DWORD flags);
  HRESULT getPrivateData(REFGUID tag, void *data, DWORD *size);
  HRESULT freePrivateData(REFGUID tag);
  DWORD
  uniqueness() const {
    return uniqueness_;
  }
  void
  changeUniqueness() {
    uniqueness_++;
  }
  DWORD priority = 0;
  DWORD lod = 0;

private:
  DDrawSurface(DDrawInterface *ddraw, const DDSURFACEDESC2 &desc, D3DFORMAT format, DDrawSurface *root);

  // Makes the d3d9 surfaces for the chain; fails if d3d9 can't hold the format.
  HRESULT createCore();
  // Locks the whole surface for a CPU blit or fill.
  HRESULT lockCore(D3DLOCKED_RECT &locked, DWORD flags);
  // The surface's pixels changed where the screen shows them: present if it's the primary.
  void written();
  // A CPU blit between two surfaces of one format, or a fill; for what the GPU path can't do.
  HRESULT bltCpu(const RECT &dst_rect, DDrawSurface *src, const RECT &src_rect, DWORD flags, const DDBLTFX *fx);
  HRESULT fill(const RECT &rect, DWORD flags, const DDBLTFX &fx);

  DDrawInterface *ddraw_; // holds a reference, as the root of a chain
  DDSURFACEDESC2 desc_;
  D3DFORMAT format_;
  Com<IDirect3DSurface9> core_;
  Com<IDirect3DBaseTexture9> texture_; // on the root of a texture chain
  bool gpu_ = false;                  // in D3DPOOL_DEFAULT, where StretchRect and ColorFill work
  bool render_target_ = false;        // made with D3DUSAGE_RENDERTARGET, a StretchRect destination
  UINT bytes_ = 0;                    // per pixel, or per 4x4 block of a DXT format
  DDrawSurface *root_;                  // the chain's first surface; this one if it is
  std::vector<DDrawSurface *> chain_;   // on the root: every surface of the chain, the root first
  DDrawSurface *next_ = nullptr;        // the next surface in a flip or mipmap chain
  std::vector<DDrawSurface *> attached_; // attached with AddAttachedSurface, holding references
  std::atomic<ULONG> refs_ = 0;            // on the root: the whole chain's references
  Com<DDrawClipper> clipper_;
  Com<DDrawPalette> palette_;
  DDCOLORKEY keys_[4] = {};
  DWORD key_set_ = 0; // DDCKEY_* of the keys set
  bool locked_ = false;
  RECT lock_rect_ = {};
  bool dc_ = false;
  uint64_t content_serial_ = 0;
  DWORD uniqueness_ = 1;
  std::map<GUID, std::vector<uint8_t>, bool (*)(const GUID &, const GUID &)> private_data_;

  DDrawSurfaceIface<1> iface1_{this};
  DDrawSurfaceIface<2> iface2_{this};
  DDrawSurfaceIface<3> iface3_{this};
  DDrawSurfaceIface<4> iface4_{this};
  DDrawSurfaceIface<7> iface7_{this};
};

// The surface whose GetDC returned `hdc`, as IDirectDrawSurface4.
HRESULT DDrawSurfaceFromDC(HDC hdc, IDirectDrawSurface4 **ppSurface);

// Describes a DDSURFACEDESC as a DDSURFACEDESC2 and back.
void DDrawDescToDesc2(const DDSURFACEDESC &in, DDSURFACEDESC2 &out);
void DDrawDesc2ToDesc(const DDSURFACEDESC2 &in, DDSURFACEDESC &out);

} // namespace dxvk
