/*
 * DirectDraw palettes. Behaviour as observed in Wine's dlls/ddraw/palette.c.
 */

#include "ddraw_log.h"
#include "ddraw_palette.h"
#include "ddraw_interface.h"

namespace dxvk {

namespace {

unsigned
PaletteSize(DWORD flags) {
  switch (flags & (DDPCAPS_1BIT | DDPCAPS_2BIT | DDPCAPS_4BIT | DDPCAPS_8BIT)) {
  case DDPCAPS_1BIT:
    return 2;
  case DDPCAPS_2BIT:
    return 4;
  case DDPCAPS_4BIT:
    return 16;
  case DDPCAPS_8BIT:
    return 256;
  default:
    return 0;
  }
}

} // namespace

DDrawPalette::DDrawPalette(DDrawInterface *ddraw, DWORD flags, unsigned size)
    : ddraw_(ddraw), flags_(flags), size_(size) {
  static_cast<IDirectDraw7 *>(ddraw_)->AddRef();
}

DDrawPalette::~DDrawPalette() {
  static_cast<IDirectDraw7 *>(ddraw_)->Release();
}

HRESULT STDMETHODCALLTYPE
DDrawPalette::QueryInterface(REFIID riid, void **ppvObject) {
  return DDrawLogged("IDirectDrawPalette", 0, "QueryInterface", this, [&]() -> HRESULT {
    if (!ppvObject)
      return E_POINTER;
    *ppvObject = nullptr;
    if (riid != __uuidof(IUnknown) && riid != __uuidof(IDirectDrawPalette))
      return E_NOINTERFACE;
    AddRef();
    *ppvObject = static_cast<IDirectDrawPalette *>(this);
    return S_OK;
  });
}

HRESULT STDMETHODCALLTYPE
DDrawPalette::GetCaps(LPDWORD lpdwCaps) {
  return DDrawLogged("IDirectDrawPalette", 0, "GetCaps", this, [&]() -> HRESULT {
    if (!lpdwCaps)
      return DDERR_INVALIDPARAMS;
    *lpdwCaps = flags_ | (on_primary_ ? DDPCAPS_PRIMARYSURFACE : 0);
    return DD_OK;
  });
}

HRESULT STDMETHODCALLTYPE
DDrawPalette::GetEntries(DWORD dwFlags, DWORD dwBase, DWORD dwNumEntries, LPPALETTEENTRY lpEntries) {
  return DDrawLogged("IDirectDrawPalette", 0, "GetEntries", this, [&]() -> HRESULT {
    if (!lpEntries || dwFlags || dwBase > size_ || dwNumEntries > size_ - dwBase)
      return DDERR_INVALIDPARAMS;
    if (flags_ & DDPCAPS_8BITENTRIES) {
      auto *index = reinterpret_cast<BYTE *>(lpEntries);
      for (DWORD i = 0; i < dwNumEntries; i++)
        index[i] = colors_[dwBase + i].peRed;
      return DD_OK;
    }
    for (DWORD i = 0; i < dwNumEntries; i++)
      lpEntries[i] = colors_[dwBase + i];
    return DD_OK;
  });
}

HRESULT STDMETHODCALLTYPE
DDrawPalette::Initialize(LPDIRECTDRAW lpDD, DWORD dwFlags, LPPALETTEENTRY lpDDColorTable) {
  return DDrawLogged("IDirectDrawPalette", 0, "Initialize", this, [&]() -> HRESULT {
    return DDERR_ALREADYINITIALIZED;
  });
}

HRESULT STDMETHODCALLTYPE
DDrawPalette::SetEntries(DWORD dwFlags, DWORD dwStartingEntry, DWORD dwCount, LPPALETTEENTRY lpEntries) {
  return DDrawLogged("IDirectDrawPalette", 0, "SetEntries", this, [&]() -> HRESULT {
    if (!lpEntries || dwStartingEntry > size_ || dwCount > size_ - dwStartingEntry)
      return DDERR_INVALIDPARAMS;
    if (flags_ & DDPCAPS_8BITENTRIES) {
      // the entries are indices into the primary's palette, stored where the red byte goes
      const auto *index = reinterpret_cast<const BYTE *>(lpEntries);
      for (DWORD i = 0; i < dwCount; i++)
        colors_[dwStartingEntry + i].peRed = index[i];
    } else {
      for (DWORD i = 0; i < dwCount; i++)
        colors_[dwStartingEntry + i] = lpEntries[i];
      if (size_ == 256 && !(flags_ & DDPCAPS_ALLOW256)) {
        colors_[0] = {0, 0, 0, colors_[0].peFlags};
        colors_[255] = {255, 255, 255, colors_[255].peFlags};
      }
    }
    serial_++;
    if (on_primary_)
      ddraw_->primaryPaletteChanged();
    return DD_OK;
  });
}

HRESULT
DDrawCreatePalette(DDrawInterface *ddraw, DWORD flags, LPPALETTEENTRY entries, IDirectDrawPalette **ppPalette) {
  if (!ppPalette || !entries)
    return DDERR_INVALIDPARAMS;
  *ppPalette = nullptr;
  unsigned size = PaletteSize(flags);
  if (!size)
    return DDERR_INVALIDPARAMS;
  // 8-bit entries index another palette, so only a palette of fewer than 256 entries has them
  if ((flags & DDPCAPS_8BITENTRIES) && size == 256)
    return DDERR_INVALIDPARAMS;
  auto *palette = new DDrawPalette(ddraw, flags & ~DDPCAPS_PRIMARYSURFACE, size);
  palette->SetEntries(0, 0, size, entries);
  *ppPalette = palette;
  return DD_OK;
}

} // namespace dxvk
