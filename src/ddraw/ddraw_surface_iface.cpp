/*
 * The versioned IDirectDrawSurface interfaces: each forwards to its DDrawSurface.
 */

#include "ddraw_log.h"
#include "ddraw_surface.h"
#include "../util/log/log.h"
#include <cstring>
#include <type_traits>

namespace dxvk {

namespace {

constexpr bool
IsDesc2(DWORD size) {
  return size == sizeof(DDSURFACEDESC2);
}

// Copies a DDSURFACEDESC2 out as the caller's description, checking its dwSize.
template <typename Desc>
HRESULT
DescOut(const DDSURFACEDESC2 &in, Desc *out) {
  if (!out)
    return DDERR_INVALIDPARAMS;
  if constexpr (std::is_same_v<Desc, DDSURFACEDESC2>) {
    if (!IsDesc2(out->dwSize))
      return DDERR_INVALIDPARAMS;
    *out = in;
  } else {
    if (out->dwSize != sizeof(DDSURFACEDESC))
      return DDERR_INVALIDPARAMS;
    DDrawDesc2ToDesc(in, *out);
  }
  return DD_OK;
}

template <typename Caps>
DDSCAPS2
CapsIn(const Caps &caps) {
  DDSCAPS2 out = {};
  if constexpr (std::is_same_v<Caps, DDSCAPS2>)
    out = caps;
  else
    out.dwCaps = caps.dwCaps;
  return out;
}

} // namespace

template <int V>
HRESULT STDMETHODCALLTYPE
DDrawSurfaceIface<V>::QueryInterface(REFIID riid, void **ppvObject) {
  return DDrawLogged("IDirectDrawSurface", V, "QueryInterface", this, [&]() -> HRESULT {
    return surface_->queryInterface(riid, ppvObject);
  });
}

template <int V>
ULONG STDMETHODCALLTYPE
DDrawSurfaceIface<V>::AddRef() {
  return surface_->addRef();
}

template <int V>
ULONG STDMETHODCALLTYPE
DDrawSurfaceIface<V>::Release() {
  return surface_->release();
}

template <int V>
HRESULT STDMETHODCALLTYPE
DDrawSurfaceIface<V>::AddAttachedSurface(Iface *lpDDSAttachedSurface) {
  return DDrawLogged("IDirectDrawSurface", V, "AddAttachedSurface", this, [&]() -> HRESULT {
    return surface_->addAttached(DDrawSurface::from<V>(lpDDSAttachedSurface));
  });
}

template <int V>
HRESULT STDMETHODCALLTYPE
DDrawSurfaceIface<V>::AddOverlayDirtyRect(LPRECT lpRect) {
  return DDrawLogged("IDirectDrawSurface", V, "AddOverlayDirtyRect", this, [&]() -> HRESULT {
    return DDERR_UNSUPPORTED;
  });
}

template <int V>
HRESULT STDMETHODCALLTYPE
DDrawSurfaceIface<V>::Blt(
    LPRECT lpDestRect, Iface *lpDDSrcSurface, LPRECT lpSrcRect, DWORD dwFlags, LPDDBLTFX lpDDBltFx
) {
  return DDrawLogged("IDirectDrawSurface", V, "Blt", this, [&]() -> HRESULT {
    return surface_->blt(lpDestRect, DDrawSurface::from<V>(lpDDSrcSurface), lpSrcRect, dwFlags, lpDDBltFx);
  });
}

template <int V>
HRESULT STDMETHODCALLTYPE
DDrawSurfaceIface<V>::BltBatch(LPDDBLTBATCH lpDDBltBatch, DWORD dwCount, DWORD dwFlags) {
  return DDrawLogged("IDirectDrawSurface", V, "BltBatch", this, [&]() -> HRESULT {
    return DDERR_UNSUPPORTED;
  });
}

template <int V>
HRESULT STDMETHODCALLTYPE
DDrawSurfaceIface<V>::BltFast(DWORD dwX, DWORD dwY, Iface *lpDDSrcSurface, LPRECT lpSrcRect, DWORD dwTrans) {
  return DDrawLogged("IDirectDrawSurface", V, "BltFast", this, [&]() -> HRESULT {
    return surface_->bltFast(dwX, dwY, DDrawSurface::from<V>(lpDDSrcSurface), lpSrcRect, dwTrans);
  });
}

template <int V>
HRESULT STDMETHODCALLTYPE
DDrawSurfaceIface<V>::DeleteAttachedSurface(DWORD dwFlags, Iface *lpDDSAttachedSurface) {
  return DDrawLogged("IDirectDrawSurface", V, "DeleteAttachedSurface", this, [&]() -> HRESULT {
    return surface_->deleteAttached(dwFlags, DDrawSurface::from<V>(lpDDSAttachedSurface));
  });
}

template <int V>
HRESULT STDMETHODCALLTYPE
DDrawSurfaceIface<V>::EnumAttachedSurfaces(LPVOID lpContext, typename Traits::EnumCallback lpEnumSurfacesCallback) {
  return DDrawLogged("IDirectDrawSurface", V, "EnumAttachedSurfaces", this, [&]() -> HRESULT {
    return surface_->enumAttached(V, lpContext, reinterpret_cast<void *>(lpEnumSurfacesCallback));
  });
}

template <int V>
HRESULT STDMETHODCALLTYPE
DDrawSurfaceIface<V>::EnumOverlayZOrders(DWORD dwFlags, LPVOID lpContext, typename Traits::EnumCallback lpfnCallback) {
  return DDrawLogged("IDirectDrawSurface", V, "EnumOverlayZOrders", this, [&]() -> HRESULT {
    return DD_OK;
  });
}

template <int V>
HRESULT STDMETHODCALLTYPE
DDrawSurfaceIface<V>::Flip(Iface *lpDDSurfaceTargetOverride, DWORD dwFlags) {
  return DDrawLogged("IDirectDrawSurface", V, "Flip", this, [&]() -> HRESULT {
    return surface_->flip(DDrawSurface::from<V>(lpDDSurfaceTargetOverride), dwFlags);
  });
}

template <int V>
HRESULT STDMETHODCALLTYPE
DDrawSurfaceIface<V>::GetAttachedSurface(Caps *lpDDSCaps, Iface **lplpDDAttachedSurface) {
  return DDrawLogged("IDirectDrawSurface", V, "GetAttachedSurface", this, [&]() -> HRESULT {
    if (!lpDDSCaps)
      return DDERR_INVALIDPARAMS;
    return surface_->getAttached(CapsIn(*lpDDSCaps), V, reinterpret_cast<void **>(lplpDDAttachedSurface));
  });
}

template <int V>
HRESULT STDMETHODCALLTYPE
DDrawSurfaceIface<V>::GetBltStatus(DWORD dwFlags) {
  return DDrawLogged("IDirectDrawSurface", V, "GetBltStatus", this, [&]() -> HRESULT {
    return DD_OK;
  });
}

template <int V>
HRESULT STDMETHODCALLTYPE
DDrawSurfaceIface<V>::GetCaps(Caps *lpDDSCaps) {
  return DDrawLogged("IDirectDrawSurface", V, "GetCaps", this, [&]() -> HRESULT {
    if (!lpDDSCaps)
      return DDERR_INVALIDPARAMS;
    DDSCAPS2 caps;
    surface_->getCaps(caps);
    if constexpr (std::is_same_v<Caps, DDSCAPS2>)
      *lpDDSCaps = caps;
    else
      lpDDSCaps->dwCaps = caps.dwCaps;
    return DD_OK;
  });
}

template <int V>
HRESULT STDMETHODCALLTYPE
DDrawSurfaceIface<V>::GetClipper(LPDIRECTDRAWCLIPPER *lplpDDClipper) {
  return DDrawLogged("IDirectDrawSurface", V, "GetClipper", this, [&]() -> HRESULT {
    return surface_->getClipper(lplpDDClipper);
  });
}

template <int V>
HRESULT STDMETHODCALLTYPE
DDrawSurfaceIface<V>::GetColorKey(DWORD dwFlags, LPDDCOLORKEY lpDDColorKey) {
  return DDrawLogged("IDirectDrawSurface", V, "GetColorKey", this, [&]() -> HRESULT {
    return surface_->getColorKey(dwFlags, lpDDColorKey);
  });
}

template <int V>
HRESULT STDMETHODCALLTYPE
DDrawSurfaceIface<V>::GetDC(HDC *lphDC) {
  return DDrawLogged("IDirectDrawSurface", V, "GetDC", this, [&]() -> HRESULT {
    return surface_->getDC(lphDC);
  });
}

template <int V>
HRESULT STDMETHODCALLTYPE
DDrawSurfaceIface<V>::GetFlipStatus(DWORD dwFlags) {
  return DDrawLogged("IDirectDrawSurface", V, "GetFlipStatus", this, [&]() -> HRESULT {
    return DD_OK;
  });
}

template <int V>
HRESULT STDMETHODCALLTYPE
DDrawSurfaceIface<V>::GetOverlayPosition(LPLONG lplX, LPLONG lplY) {
  return DDrawLogged("IDirectDrawSurface", V, "GetOverlayPosition", this, [&]() -> HRESULT {
    return DDERR_NOTAOVERLAYSURFACE;
  });
}

template <int V>
HRESULT STDMETHODCALLTYPE
DDrawSurfaceIface<V>::GetPalette(LPDIRECTDRAWPALETTE *lplpDDPalette) {
  return DDrawLogged("IDirectDrawSurface", V, "GetPalette", this, [&]() -> HRESULT {
    return surface_->getPalette(lplpDDPalette);
  });
}

template <int V>
HRESULT STDMETHODCALLTYPE
DDrawSurfaceIface<V>::GetPixelFormat(LPDDPIXELFORMAT lpDDPixelFormat) {
  return DDrawLogged("IDirectDrawSurface", V, "GetPixelFormat", this, [&]() -> HRESULT {
    return surface_->getPixelFormat(lpDDPixelFormat);
  });
}

template <int V>
HRESULT STDMETHODCALLTYPE
DDrawSurfaceIface<V>::GetSurfaceDesc(Desc *lpDDSurfaceDesc) {
  return DDrawLogged("IDirectDrawSurface", V, "GetSurfaceDesc", this, [&]() -> HRESULT {
    DDSURFACEDESC2 desc;
    surface_->getDesc(desc);
    return DescOut(desc, lpDDSurfaceDesc);
  });
}

template <int V>
HRESULT STDMETHODCALLTYPE
DDrawSurfaceIface<V>::Initialize(LPDIRECTDRAW lpDD, Desc *lpDDSurfaceDesc) {
  return DDrawLogged("IDirectDrawSurface", V, "Initialize", this, [&]() -> HRESULT {
    return DDERR_ALREADYINITIALIZED;
  });
}

template <int V>
HRESULT STDMETHODCALLTYPE
DDrawSurfaceIface<V>::IsLost() {
  return DDrawLogged("IDirectDrawSurface", V, "IsLost", this, [&]() -> HRESULT {
    return DD_OK;
  });
}

template <int V>
HRESULT STDMETHODCALLTYPE
DDrawSurfaceIface<V>::Lock(LPRECT lpDestRect, Desc *lpDDSurfaceDesc, DWORD dwFlags, HANDLE hEvent) {
  return DDrawLogged("IDirectDrawSurface", V, "Lock", this, [&]() -> HRESULT {
    if (!lpDDSurfaceDesc)
      return DDERR_INVALIDPARAMS;
    if (lpDDSurfaceDesc->dwSize != sizeof(DDSURFACEDESC) && !IsDesc2(lpDDSurfaceDesc->dwSize))
      return DDERR_INVALIDPARAMS;
    DDSURFACEDESC2 desc;
    HRESULT hr = surface_->lock(lpDestRect, desc, dwFlags);
    if (FAILED(hr))
      return hr;
    return DescOut(desc, lpDDSurfaceDesc);
  });
}

template <int V>
HRESULT STDMETHODCALLTYPE
DDrawSurfaceIface<V>::ReleaseDC(HDC hDC) {
  return DDrawLogged("IDirectDrawSurface", V, "ReleaseDC", this, [&]() -> HRESULT {
    return surface_->releaseDC(hDC);
  });
}

template <int V>
HRESULT STDMETHODCALLTYPE
DDrawSurfaceIface<V>::Restore() {
  return DDrawLogged("IDirectDrawSurface", V, "Restore", this, [&]() -> HRESULT {
    return DD_OK;
  });
}

template <int V>
HRESULT STDMETHODCALLTYPE
DDrawSurfaceIface<V>::SetClipper(LPDIRECTDRAWCLIPPER lpDDClipper) {
  return DDrawLogged("IDirectDrawSurface", V, "SetClipper", this, [&]() -> HRESULT {
    return surface_->setClipper(lpDDClipper);
  });
}

template <int V>
HRESULT STDMETHODCALLTYPE
DDrawSurfaceIface<V>::SetColorKey(DWORD dwFlags, LPDDCOLORKEY lpDDColorKey) {
  return DDrawLogged("IDirectDrawSurface", V, "SetColorKey", this, [&]() -> HRESULT {
    return surface_->setColorKey(dwFlags, lpDDColorKey);
  });
}

template <int V>
HRESULT STDMETHODCALLTYPE
DDrawSurfaceIface<V>::SetOverlayPosition(LONG lX, LONG lY) {
  return DDrawLogged("IDirectDrawSurface", V, "SetOverlayPosition", this, [&]() -> HRESULT {
    return DDERR_NOTAOVERLAYSURFACE;
  });
}

template <int V>
HRESULT STDMETHODCALLTYPE
DDrawSurfaceIface<V>::SetPalette(LPDIRECTDRAWPALETTE lpDDPalette) {
  return DDrawLogged("IDirectDrawSurface", V, "SetPalette", this, [&]() -> HRESULT {
    return surface_->setPalette(lpDDPalette);
  });
}

template <int V>
HRESULT STDMETHODCALLTYPE
DDrawSurfaceIface<V>::Unlock(typename Traits::UnlockArg lpSurfaceData) {
  return DDrawLogged("IDirectDrawSurface", V, "Unlock", this, [&]() -> HRESULT {
    // versions 1-3 pass the locked pointer, 4 and 7 the locked rectangle; neither changes what unlocks
    return surface_->unlock(nullptr);
  });
}

template <int V>
HRESULT STDMETHODCALLTYPE
DDrawSurfaceIface<V>::UpdateOverlay(
    LPRECT lpSrcRect, Iface *lpDDDestSurface, LPRECT lpDestRect, DWORD dwFlags, LPDDOVERLAYFX lpDDOverlayFx
) {
  return DDrawLogged("IDirectDrawSurface", V, "UpdateOverlay", this, [&]() -> HRESULT {
    ERR("ddraw: overlays aren't handled");
    return DDERR_NOTAOVERLAYSURFACE;
  });
}

template <int V>
HRESULT STDMETHODCALLTYPE
DDrawSurfaceIface<V>::UpdateOverlayDisplay(DWORD dwFlags) {
  return DDrawLogged("IDirectDrawSurface", V, "UpdateOverlayDisplay", this, [&]() -> HRESULT {
    return DDERR_NOTAOVERLAYSURFACE;
  });
}

template <int V>
HRESULT STDMETHODCALLTYPE
DDrawSurfaceIface<V>::UpdateOverlayZOrder(DWORD dwFlags, Iface *lpDDSReference) {
  return DDrawLogged("IDirectDrawSurface", V, "UpdateOverlayZOrder", this, [&]() -> HRESULT {
    return DDERR_NOTAOVERLAYSURFACE;
  });
}

template <int V>
HRESULT STDMETHODCALLTYPE
DDrawSurfaceIface<V>::GetDDInterface(LPVOID *lplpDD) {
  return DDrawLogged("IDirectDrawSurface", V, "GetDDInterface", this, [&]() -> HRESULT {
    return surface_->getDDInterface(V, lplpDD);
  });
}

template <int V>
HRESULT STDMETHODCALLTYPE
DDrawSurfaceIface<V>::PageLock(DWORD dwFlags) {
  return DDrawLogged("IDirectDrawSurface", V, "PageLock", this, [&]() -> HRESULT {
    return DD_OK;
  });
}

template <int V>
HRESULT STDMETHODCALLTYPE
DDrawSurfaceIface<V>::PageUnlock(DWORD dwFlags) {
  return DDrawLogged("IDirectDrawSurface", V, "PageUnlock", this, [&]() -> HRESULT {
    return DD_OK;
  });
}

template <int V>
HRESULT STDMETHODCALLTYPE
DDrawSurfaceIface<V>::SetSurfaceDesc(Desc *lpDDSD, DWORD dwFlags) {
  return DDrawLogged("IDirectDrawSurface", V, "SetSurfaceDesc", this, [&]() -> HRESULT {
    ERR("ddraw: SetSurfaceDesc isn't handled");
    return DDERR_UNSUPPORTED;
  });
}

template <int V>
HRESULT STDMETHODCALLTYPE
DDrawSurfaceIface<V>::SetPrivateData(REFGUID tag, LPVOID pData, DWORD cbSize, DWORD dwFlags) {
  return DDrawLogged("IDirectDrawSurface", V, "SetPrivateData", this, [&]() -> HRESULT {
    return surface_->setPrivateData(tag, pData, cbSize, dwFlags);
  });
}

template <int V>
HRESULT STDMETHODCALLTYPE
DDrawSurfaceIface<V>::GetPrivateData(REFGUID tag, LPVOID pBuffer, LPDWORD pcbBufferSize) {
  return DDrawLogged("IDirectDrawSurface", V, "GetPrivateData", this, [&]() -> HRESULT {
    return surface_->getPrivateData(tag, pBuffer, pcbBufferSize);
  });
}

template <int V>
HRESULT STDMETHODCALLTYPE
DDrawSurfaceIface<V>::FreePrivateData(REFGUID tag) {
  return DDrawLogged("IDirectDrawSurface", V, "FreePrivateData", this, [&]() -> HRESULT {
    return surface_->freePrivateData(tag);
  });
}

template <int V>
HRESULT STDMETHODCALLTYPE
DDrawSurfaceIface<V>::GetUniquenessValue(LPDWORD pValue) {
  return DDrawLogged("IDirectDrawSurface", V, "GetUniquenessValue", this, [&]() -> HRESULT {
    if (!pValue)
      return DDERR_INVALIDPARAMS;
    *pValue = surface_->uniqueness();
    return DD_OK;
  });
}

template <int V>
HRESULT STDMETHODCALLTYPE
DDrawSurfaceIface<V>::ChangeUniquenessValue() {
  return DDrawLogged("IDirectDrawSurface", V, "ChangeUniquenessValue", this, [&]() -> HRESULT {
    surface_->changeUniqueness();
    return DD_OK;
  });
}

template <int V>
HRESULT STDMETHODCALLTYPE
DDrawSurfaceIface<V>::SetPriority(DWORD prio) {
  return DDrawLogged("IDirectDrawSurface", V, "SetPriority", this, [&]() -> HRESULT {
    surface_->priority = prio;
    return DD_OK;
  });
}

template <int V>
HRESULT STDMETHODCALLTYPE
DDrawSurfaceIface<V>::GetPriority(LPDWORD prio) {
  return DDrawLogged("IDirectDrawSurface", V, "GetPriority", this, [&]() -> HRESULT {
    if (!prio)
      return DDERR_INVALIDPARAMS;
    *prio = surface_->priority;
    return DD_OK;
  });
}

template <int V>
HRESULT STDMETHODCALLTYPE
DDrawSurfaceIface<V>::SetLOD(DWORD lod) {
  return DDrawLogged("IDirectDrawSurface", V, "SetLOD", this, [&]() -> HRESULT {
    surface_->lod = lod;
    return DD_OK;
  });
}

template <int V>
HRESULT STDMETHODCALLTYPE
DDrawSurfaceIface<V>::GetLOD(LPDWORD lod) {
  return DDrawLogged("IDirectDrawSurface", V, "GetLOD", this, [&]() -> HRESULT {
    if (!lod)
      return DDERR_INVALIDPARAMS;
    *lod = surface_->lod;
    return DD_OK;
  });
}

template class DDrawSurfaceIface<1>;
template class DDrawSurfaceIface<2>;
template class DDrawSurfaceIface<3>;
template class DDrawSurfaceIface<4>;
template class DDrawSurfaceIface<7>;

} // namespace dxvk
