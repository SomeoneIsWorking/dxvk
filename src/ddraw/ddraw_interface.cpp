/*
 * The DirectDraw object, on DXVK's d3d9.
 */

#include "ddraw_log.h"
#include "../util/com/com_guid.h"
#include "ddraw_interface.h"
#include "ddraw_clipper.h"
#include "ddraw_format.h"
#include "ddraw_palette.h"
#include "ddraw_surface.h"
#include "../d3d9/d3d9_bridge.h"
#include "../util/log/log.h"
#include <algorithm>
#include <cstring>
#include <type_traits>

namespace dxvk {

namespace {

// Video memory reported to the application: enough for any DirectDraw game, small enough that a
// 32-bit signed count stays positive.
constexpr DWORD kVidMem = 512u * 1024u * 1024u;

constexpr DWORD kStrideAlignment = 4; // the d3d9 core aligns rows to 4 bytes

constexpr DWORD kFourCCs[] = {
    MAKEFOURCC('D', 'X', 'T', '1'), MAKEFOURCC('D', 'X', 'T', '2'), MAKEFOURCC('D', 'X', 'T', '3'),
    MAKEFOURCC('D', 'X', 'T', '4'), MAKEFOURCC('D', 'X', 'T', '5'),
};

constexpr DWORD kEmulatedDepths[] = {32, 16, 8};

DWORD
ModePitch(const DDrawMode &mode) {
  DWORD bytes = mode.width * (mode.bpp / 8);
  return (bytes + kStrideAlignment - 1) & ~(kStrideAlignment - 1);
}

template <typename Desc> constexpr bool kIsDesc2 = std::is_same_v<Desc, DDSURFACEDESC2>;

// The current time in 1/`rate`-second frames, and the fraction of the current frame passed.
double
FramePosition(DWORD rate) {
  LARGE_INTEGER now, freq;
  QueryPerformanceCounter(&now);
  QueryPerformanceFrequency(&freq);
  return double(now.QuadPart) * double(rate ? rate : 60) / double(freq.QuadPart);
}

} // namespace

void
DDrawFillCaps(DDCAPS *out, DWORD vidmem_total, DWORD vidmem_free) {
  DDCAPS caps = {};
  caps.dwSize = sizeof(caps);
  const DWORD ckey = DDCKEYCAPS_DESTBLT | DDCKEYCAPS_SRCBLT;
  const DWORD fx = DDFXCAPS_BLTALPHA | DDFXCAPS_BLTMIRRORLEFTRIGHT | DDFXCAPS_BLTMIRRORUPDOWN |
                   DDFXCAPS_BLTROTATION90 | DDFXCAPS_BLTSHRINKX | DDFXCAPS_BLTSHRINKXN | DDFXCAPS_BLTSHRINKY |
                   DDFXCAPS_BLTSHRINKYN | DDFXCAPS_BLTSTRETCHX | DDFXCAPS_BLTSTRETCHXN | DDFXCAPS_BLTSTRETCHY |
                   DDFXCAPS_BLTSTRETCHYN;
  const DWORD blit = DDCAPS_BLT | DDCAPS_BLTCOLORFILL | DDCAPS_BLTDEPTHFILL | DDCAPS_BLTSTRETCH |
                     DDCAPS_CANBLTSYSMEM | DDCAPS_CANCLIP | DDCAPS_CANCLIPSTRETCHED | DDCAPS_COLORKEY |
                     DDCAPS_COLORKEYHWASSIST;
  caps.dwCaps = DDCAPS_GDI | DDCAPS_PALETTE | DDCAPS_3D | DDCAPS_ALIGNSTRIDE | blit;
  caps.dwCaps2 = DDCAPS2_CERTIFIED | DDCAPS2_NOPAGELOCKREQUIRED | DDCAPS2_PRIMARYGAMMA | DDCAPS2_WIDESURFACES |
                 DDCAPS2_CANRENDERWINDOWED;
  caps.dwCKeyCaps = ckey;
  caps.dwFXCaps = fx;
  caps.dwPalCaps = DDPCAPS_8BIT | DDPCAPS_PRIMARYSURFACE;
  caps.dwZBufferBitDepths = DDBD_16 | DDBD_24 | DDBD_32;
  caps.dwAlignStrideAlign = kStrideAlignment;
  caps.dwVidMemTotal = vidmem_total;
  caps.dwVidMemFree = vidmem_free;
  caps.dwNumFourCCCodes = std::size(kFourCCs);
  caps.ddsCaps.dwCaps = DDSCAPS_BACKBUFFER | DDSCAPS_COMPLEX | DDSCAPS_FLIP | DDSCAPS_FRONTBUFFER |
                        DDSCAPS_OFFSCREENPLAIN | DDSCAPS_PALETTE | DDSCAPS_PRIMARYSURFACE | DDSCAPS_SYSTEMMEMORY |
                        DDSCAPS_TEXTURE | DDSCAPS_3DDEVICE | DDSCAPS_VIDEOMEMORY | DDSCAPS_ZBUFFER |
                        DDSCAPS_MIPMAP | DDSCAPS_LOCALVIDMEM;
  caps.ddsOldCaps.dwCaps = caps.ddsCaps.dwCaps;
  caps.dwSVBCaps = caps.dwVSBCaps = caps.dwSSBCaps = blit;
  caps.dwSVBCKeyCaps = caps.dwVSBCKeyCaps = caps.dwSSBCKeyCaps = ckey;
  caps.dwSVBFXCaps = caps.dwVSBFXCaps = caps.dwSSBFXCaps = fx;
  // the caller's dwSize says which version of DDCAPS it has
  DWORD size = std::min<DWORD>(out->dwSize, sizeof(caps));
  std::memcpy(out, &caps, size);
  out->dwSize = size;
}

DDrawInterface::DDrawInterface(Com<IDirect3D9> d3d9, bool initialized)
    : d3d9_(std::move(d3d9)), initialized_(initialized) {
  D3DDISPLAYMODE current = {};
  if (SUCCEEDED(d3d9_->GetAdapterDisplayMode(0, &current)))
    desktop_ = {current.Width, current.Height, 32, current.RefreshRate};
  else
    desktop_ = {1024, 768, 32, 60};
  mode_ = desktop_;
}

DDrawInterface::~DDrawInterface() {
  RestoreDisplayMode();
  // what presents through the device goes before it
  present_chain_ = nullptr;
  p8_cpu_ = nullptr;
  p8_gpu_ = nullptr;
  depth_fill_target_ = nullptr;
  device_ = nullptr;
  if (device_window_)
    DestroyWindow(device_window_);
}

HRESULT STDMETHODCALLTYPE
DDrawInterface::QueryInterface(REFIID riid, void **ppvObject) {
  return DDrawLogged("IDirectDraw", 0, "QueryInterface", this, [&]() -> HRESULT {
    if (!ppvObject)
      return E_POINTER;
    *ppvObject = nullptr;
    if (riid == __uuidof(IUnknown) || riid == __uuidof(IDirectDraw7))
      *ppvObject = static_cast<IDirectDraw7 *>(this);
    else if (riid == __uuidof(IDirectDraw4))
      *ppvObject = static_cast<IDirectDraw4 *>(this);
    else if (riid == __uuidof(IDirectDraw2))
      *ppvObject = static_cast<IDirectDraw2 *>(this);
    else if (riid == __uuidof(IDirectDraw))
      *ppvObject = static_cast<IDirectDraw *>(this);
    else if (riid == __uuidof(d3d7::IDirect3D7))
      *ppvObject = static_cast<d3d7::IDirect3D7 *>(this);
    if (!*ppvObject) {
      WARN("ddraw: QueryInterface for an unknown interface ", str::format(riid));
      return E_NOINTERFACE;
    }
    AddRef();
    return S_OK;
  });
}

HRESULT STDMETHODCALLTYPE
DDrawInterface::Compact() {
  return DDrawLogged("IDirectDraw", 0, "Compact", this, [&]() -> HRESULT {
    return DD_OK;
  });
}

HRESULT STDMETHODCALLTYPE
DDrawInterface::FlipToGDISurface() {
  return DDrawLogged("IDirectDraw", 0, "FlipToGDISurface", this, [&]() -> HRESULT {
    return DD_OK;
  });
}

HRESULT STDMETHODCALLTYPE
DDrawInterface::GetCaps(LPDDCAPS lpDDDriverCaps, LPDDCAPS lpDDHELCaps) {
  return DDrawLogged("IDirectDraw", 0, "GetCaps", this, [&]() -> HRESULT {
    if (!lpDDDriverCaps && !lpDDHELCaps)
      return DDERR_INVALIDPARAMS;
    if (lpDDDriverCaps)
      DDrawFillCaps(lpDDDriverCaps, kVidMem, kVidMem);
    if (lpDDHELCaps)
      DDrawFillCaps(lpDDHELCaps, kVidMem, kVidMem);
    return DD_OK;
  });
}

HRESULT STDMETHODCALLTYPE
DDrawInterface::GetFourCCCodes(LPDWORD lpNumCodes, LPDWORD lpCodes) {
  return DDrawLogged("IDirectDraw", 0, "GetFourCCCodes", this, [&]() -> HRESULT {
    if (!lpNumCodes)
      return DDERR_INVALIDPARAMS;
    if (lpCodes) {
      DWORD count = std::min<DWORD>(*lpNumCodes, std::size(kFourCCs));
      std::copy_n(kFourCCs, count, lpCodes);
    }
    *lpNumCodes = std::size(kFourCCs);
    return DD_OK;
  });
}

HRESULT STDMETHODCALLTYPE
DDrawInterface::GetMonitorFrequency(LPDWORD lpdwFrequency) {
  return DDrawLogged("IDirectDraw", 0, "GetMonitorFrequency", this, [&]() -> HRESULT {
    if (!lpdwFrequency)
      return DDERR_INVALIDPARAMS;
    *lpdwFrequency = mode_.refresh ? mode_.refresh : 60;
    return DD_OK;
  });
}

HRESULT STDMETHODCALLTYPE
DDrawInterface::GetScanLine(LPDWORD lpdwScanLine) {
  return DDrawLogged("IDirectDraw", 0, "GetScanLine", this, [&]() -> HRESULT {
    if (!lpdwScanLine)
      return DDERR_INVALIDPARAMS;
    // a raster of the mode's height plus a vertical blank of 1/20 of it
    double position = FramePosition(mode_.refresh);
    DWORD lines = mode_.height + mode_.height / 20;
    DWORD line = DWORD((position - double(int64_t(position))) * lines);
    if (line >= mode_.height) {
      *lpdwScanLine = 0;
      return DDERR_VERTICALBLANKINPROGRESS;
    }
    *lpdwScanLine = line;
    return DD_OK;
  });
}

HRESULT STDMETHODCALLTYPE
DDrawInterface::GetVerticalBlankStatus(WINBOOL *lpbIsInVB) {
  return DDrawLogged("IDirectDraw", 0, "GetVerticalBlankStatus", this, [&]() -> HRESULT {
    if (!lpbIsInVB)
      return DDERR_INVALIDPARAMS;
    // alternates, so a loop waiting for either edge ends
    *lpbIsInVB = (vblank_toggle_++ & 1) ? TRUE : FALSE;
    return DD_OK;
  });
}

HRESULT STDMETHODCALLTYPE
DDrawInterface::Initialize(GUID *lpGUID) {
  return DDrawLogged("IDirectDraw", 0, "Initialize", this, [&]() -> HRESULT {
    if (initialized_)
      return DDERR_ALREADYINITIALIZED;
    initialized_ = true;
    return DD_OK;
  });
}

HRESULT STDMETHODCALLTYPE
DDrawInterface::WaitForVerticalBlank(DWORD dwFlags, HANDLE hEvent) {
  return DDrawLogged("IDirectDraw", 0, "WaitForVerticalBlank", this, [&]() -> HRESULT {
    if (dwFlags & DDWAITVB_BLOCKBEGINEVENT)
      return DDERR_UNSUPPORTED;
    double position = FramePosition(mode_.refresh);
    double rest = 1.0 - (position - double(int64_t(position)));
    Sleep(DWORD(rest * 1000.0 / double(mode_.refresh ? mode_.refresh : 60)));
    return DD_OK;
  });
}

HRESULT STDMETHODCALLTYPE
DDrawInterface::SetCooperativeLevel(HWND hWnd, DWORD dwFlags) {
  if (DDrawTracing())
    TRACE("ddraw: SetCooperativeLevel window ", hWnd, " flags ", std::hex, dwFlags);
  return DDrawLogged("IDirectDraw", 0, "SetCooperativeLevel", this, [&]() -> HRESULT {
    const DWORD exclusive = DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN;
    if ((dwFlags & DDSCL_EXCLUSIVE) && !(dwFlags & DDSCL_FULLSCREEN))
      return DDERR_INVALIDPARAMS;
    if ((dwFlags & DDSCL_EXCLUSIVE) && !hWnd)
      return DDERR_INVALIDPARAMS;
    if ((dwFlags & DDSCL_NORMAL) && (dwFlags & DDSCL_EXCLUSIVE))
      return DDERR_INVALIDPARAMS;
    if (!(dwFlags & (DDSCL_NORMAL | DDSCL_EXCLUSIVE | DDSCL_SETFOCUSWINDOW | DDSCL_SETDEVICEWINDOW)))
      return DDERR_INVALIDPARAMS;
    if (dwFlags & (DDSCL_SETFOCUSWINDOW | DDSCL_SETDEVICEWINDOW)) {
      // a focus or device window alone sets the window and keeps the level
      if (hWnd)
        window_ = hWnd;
      if (!(dwFlags & (DDSCL_NORMAL | DDSCL_EXCLUSIVE)))
        return DD_OK;
    }
    bool was_exclusive = (level_ & exclusive) == exclusive;
    bool now_exclusive = (dwFlags & exclusive) == exclusive;
    if (was_exclusive && !now_exclusive)
      restoreWindow();
    if (hWnd)
      window_ = hWnd;
    level_ = dwFlags;
    if (now_exclusive && mode_set_)
      coverWindow(window_);
    return DD_OK;
  });
}

std::vector<DDrawMode>
DDrawInterface::modes() const {
  std::vector<D3DDISPLAYMODE> display;
  UINT count = d3d9_->GetAdapterModeCount(0, D3DFMT_X8R8G8B8);
  for (UINT i = 0; i < count; i++) {
    D3DDISPLAYMODE mode;
    if (SUCCEEDED(d3d9_->EnumAdapterModes(0, D3DFMT_X8R8G8B8, i, &mode)))
      display.push_back(mode);
  }
  std::vector<DDrawMode> out;
  for (DWORD bpp : kEmulatedDepths) {
    for (const auto &m : display)
      out.push_back({m.Width, m.Height, bpp, m.RefreshRate});
  }
  return out;
}

HRESULT
DDrawInterface::setMode(const DDrawMode &mode) {
  if (DDrawTracing())
    TRACE("ddraw: SetDisplayMode ", mode.width, "x", mode.height, "x", mode.bpp, " ", mode.refresh, " Hz");
  if (mode.bpp != 8 && mode.bpp != 16 && mode.bpp != 32)
    return DDERR_INVALIDMODE;
  auto all = modes();
  auto listed = std::find_if(all.begin(), all.end(), [&](const DDrawMode &m) {
    return m.width == mode.width && m.height == mode.height && m.bpp == mode.bpp &&
           (!mode.refresh || m.refresh == mode.refresh);
  });
  if (listed == all.end())
    return DDERR_INVALIDMODE;
  DEVMODEW devmode = {};
  devmode.dmSize = sizeof(devmode);
  devmode.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL;
  devmode.dmPelsWidth = mode.width;
  devmode.dmPelsHeight = mode.height;
  devmode.dmBitsPerPel = 32;
  if (mode.refresh) {
    devmode.dmFields |= DM_DISPLAYFREQUENCY;
    devmode.dmDisplayFrequency = mode.refresh;
  }
  // the display runs at 32 bits; other depths are this object's own
  if (ChangeDisplaySettingsExW(nullptr, &devmode, nullptr, CDS_FULLSCREEN, nullptr) != DISP_CHANGE_SUCCESSFUL)
    return DDERR_UNSUPPORTED;
  mode_ = *listed;
  mode_set_ = true;
  if ((level_ & (DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN)) == (DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN) && window_)
    coverWindow(window_);
  return DD_OK;
}

void
DDrawInterface::coverWindow(HWND window) {
  if (!window || !IsWindow(window))
    return;
  if (covered_window_ != window) {
    restoreWindow();
    covered_window_ = window;
    GetWindowRect(window, &covered_rect_);
    covered_style_ = GetWindowLongW(window, GWL_STYLE);
    covered_ex_style_ = GetWindowLongW(window, GWL_EXSTYLE);
  }
  SetWindowLongW(window, GWL_STYLE, (covered_style_ & ~WS_OVERLAPPEDWINDOW) | WS_POPUP);
  SetWindowLongW(window, GWL_EXSTYLE, covered_ex_style_ & ~(WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE));
  SetWindowPos(window, HWND_TOP, 0, 0, LONG(mode_.width), LONG(mode_.height), SWP_FRAMECHANGED | SWP_SHOWWINDOW);
}

void
DDrawInterface::restoreWindow() {
  HWND window = covered_window_;
  covered_window_ = nullptr;
  if (!window || !IsWindow(window))
    return;
  SetWindowLongW(window, GWL_STYLE, covered_style_);
  SetWindowLongW(window, GWL_EXSTYLE, covered_ex_style_);
  SetWindowPos(window, nullptr, covered_rect_.left, covered_rect_.top, covered_rect_.right - covered_rect_.left,
               covered_rect_.bottom - covered_rect_.top, SWP_FRAMECHANGED | SWP_NOZORDER | SWP_NOACTIVATE);
}

HRESULT STDMETHODCALLTYPE
DDrawInterface::SetDisplayMode(DWORD dwWidth, DWORD dwHeight, DWORD dwBPP) {
  return DDrawLogged("IDirectDraw", 0, "SetDisplayMode", this, [&]() -> HRESULT {
    return setMode({dwWidth, dwHeight, dwBPP, 0});
  });
}

HRESULT STDMETHODCALLTYPE
DDrawInterface::SetDisplayMode(DWORD dwWidth, DWORD dwHeight, DWORD dwBPP, DWORD dwRefreshRate, DWORD dwFlags) {
  return DDrawLogged("IDirectDraw", 0, "SetDisplayMode", this, [&]() -> HRESULT {
    return setMode({dwWidth, dwHeight, dwBPP, dwRefreshRate});
  });
}

HRESULT STDMETHODCALLTYPE
DDrawInterface::RestoreDisplayMode() {
  return DDrawLogged("IDirectDraw", 0, "RestoreDisplayMode", this, [&]() -> HRESULT {
    if (!mode_set_)
      return DD_OK;
    ChangeDisplaySettingsExW(nullptr, nullptr, nullptr, 0, nullptr);
    restoreWindow();
    mode_ = desktop_;
    mode_set_ = false;
    return DD_OK;
  });
}

template <typename Desc>
HRESULT
DDrawInterface::describeMode(Desc *desc) {
  if (!desc)
    return DDERR_INVALIDPARAMS;
  if (desc->dwSize != sizeof(DDSURFACEDESC) && desc->dwSize != sizeof(DDSURFACEDESC2))
    return DDERR_INVALIDPARAMS;
  DWORD size = desc->dwSize;
  std::memset(desc, 0, size);
  desc->dwSize = size;
  desc->dwFlags = DDSD_HEIGHT | DDSD_WIDTH | DDSD_PITCH | DDSD_PIXELFORMAT | DDSD_REFRESHRATE;
  desc->dwWidth = mode_.width;
  desc->dwHeight = mode_.height;
  desc->lPitch = LONG(ModePitch(mode_));
  desc->dwRefreshRate = mode_.refresh;
  DDrawFormatFromD3D9(DDrawDisplayFormat(mode_.bpp), desc->ddpfPixelFormat);
  return DD_OK;
}

HRESULT STDMETHODCALLTYPE
DDrawInterface::GetDisplayMode(LPDDSURFACEDESC lpDDSurfaceDesc) {
  return DDrawLogged("IDirectDraw", 0, "GetDisplayMode", this, [&]() -> HRESULT {
    return describeMode(lpDDSurfaceDesc);
  });
}

HRESULT STDMETHODCALLTYPE
DDrawInterface::GetDisplayMode(LPDDSURFACEDESC2 lpDDSurfaceDesc) {
  return DDrawLogged("IDirectDraw", 0, "GetDisplayMode", this, [&]() -> HRESULT {
    return describeMode(lpDDSurfaceDesc);
  });
}

template <typename Desc, typename Callback>
HRESULT
DDrawInterface::enumModes(DWORD flags, const Desc *filter, void *context, Callback callback) {
  if (!callback)
    return DDERR_INVALIDPARAMS;
  std::vector<DDrawMode> seen;
  for (DDrawMode mode : modes()) {
    if (!(flags & DDEDM_REFRESHRATES))
      mode.refresh = 0;
    if (filter) {
      if ((filter->dwFlags & DDSD_WIDTH) && filter->dwWidth != mode.width)
        continue;
      if ((filter->dwFlags & DDSD_HEIGHT) && filter->dwHeight != mode.height)
        continue;
      if ((filter->dwFlags & DDSD_REFRESHRATE) && filter->dwRefreshRate != mode.refresh)
        continue;
      if ((filter->dwFlags & DDSD_PIXELFORMAT) && (filter->ddpfPixelFormat.dwFlags & DDPF_RGB) &&
          filter->ddpfPixelFormat.dwRGBBitCount != mode.bpp)
        continue;
    }
    auto same = [&](const DDrawMode &m) {
      return m.width == mode.width && m.height == mode.height && m.bpp == mode.bpp && m.refresh == mode.refresh;
    };
    if (std::find_if(seen.begin(), seen.end(), same) != seen.end())
      continue;
    seen.push_back(mode);
    Desc desc = {};
    desc.dwSize = sizeof(desc);
    desc.dwFlags = DDSD_HEIGHT | DDSD_WIDTH | DDSD_PITCH | DDSD_PIXELFORMAT | DDSD_REFRESHRATE;
    desc.dwWidth = mode.width;
    desc.dwHeight = mode.height;
    desc.lPitch = LONG(ModePitch(mode));
    desc.dwRefreshRate = mode.refresh;
    DDrawFormatFromD3D9(DDrawDisplayFormat(mode.bpp), desc.ddpfPixelFormat);
    if (callback(&desc, context) == DDENUMRET_CANCEL)
      break;
  }
  return DD_OK;
}

HRESULT STDMETHODCALLTYPE
DDrawInterface::EnumDisplayModes(
    DWORD dwFlags, LPDDSURFACEDESC lpDDSurfaceDesc, LPVOID lpContext, LPDDENUMMODESCALLBACK lpEnumModesCallback
) {
  return DDrawLogged("IDirectDraw", 0, "EnumDisplayModes", this, [&]() -> HRESULT {
    return enumModes(dwFlags, lpDDSurfaceDesc, lpContext, lpEnumModesCallback);
  });
}

HRESULT STDMETHODCALLTYPE
DDrawInterface::EnumDisplayModes(
    DWORD dwFlags, LPDDSURFACEDESC2 lpDDSurfaceDesc, LPVOID lpContext, LPDDENUMMODESCALLBACK2 lpEnumModesCallback
) {
  return DDrawLogged("IDirectDraw", 0, "EnumDisplayModes", this, [&]() -> HRESULT {
    return enumModes(dwFlags, lpDDSurfaceDesc, lpContext, lpEnumModesCallback);
  });
}

HRESULT STDMETHODCALLTYPE
DDrawInterface::GetAvailableVidMem(LPDDSCAPS lpDDCaps, LPDWORD lpdwTotal, LPDWORD lpdwFree) {
  return DDrawLogged("IDirectDraw", 0, "GetAvailableVidMem", this, [&]() -> HRESULT {
    if (!lpdwTotal && !lpdwFree)
      return DDERR_INVALIDPARAMS;
    if (lpdwTotal)
      *lpdwTotal = kVidMem;
    if (lpdwFree)
      *lpdwFree = kVidMem;
    return DD_OK;
  });
}

HRESULT STDMETHODCALLTYPE
DDrawInterface::GetAvailableVidMem(LPDDSCAPS2 lpDDCaps, LPDWORD lpdwTotal, LPDWORD lpdwFree) {
  return DDrawLogged("IDirectDraw", 0, "GetAvailableVidMem", this, [&]() -> HRESULT {
    return GetAvailableVidMem(reinterpret_cast<LPDDSCAPS>(lpDDCaps), lpdwTotal, lpdwFree);
  });
}

HRESULT STDMETHODCALLTYPE
DDrawInterface::RestoreAllSurfaces() {
  return DDrawLogged("IDirectDraw", 0, "RestoreAllSurfaces", this, [&]() -> HRESULT {
    return DD_OK;
  });
}

HRESULT STDMETHODCALLTYPE
DDrawInterface::TestCooperativeLevel() {
  return DDrawLogged("IDirectDraw", 0, "TestCooperativeLevel", this, [&]() -> HRESULT {
    return DD_OK;
  });
}

HRESULT STDMETHODCALLTYPE
DDrawInterface::GetDeviceIdentifier(LPDDDEVICEIDENTIFIER pDDDI, DWORD dwFlags) {
  return DDrawLogged("IDirectDraw", 0, "GetDeviceIdentifier", this, [&]() -> HRESULT {
    if (!pDDDI)
      return DDERR_INVALIDPARAMS;
    DDDEVICEIDENTIFIER2 id2 = {};
    HRESULT hr = GetDeviceIdentifier(&id2, dwFlags);
    if (FAILED(hr))
      return hr;
    std::memcpy(pDDDI, &id2, sizeof(*pDDDI));
    return DD_OK;
  });
}

HRESULT STDMETHODCALLTYPE
DDrawInterface::GetDeviceIdentifier(LPDDDEVICEIDENTIFIER2 pDDDI, DWORD dwFlags) {
  return DDrawLogged("IDirectDraw", 0, "GetDeviceIdentifier", this, [&]() -> HRESULT {
    if (!pDDDI)
      return DDERR_INVALIDPARAMS;
    D3DADAPTER_IDENTIFIER9 adapter = {};
    d3d9_->GetAdapterIdentifier(0, 0, &adapter);
    std::memset(pDDDI, 0, sizeof(*pDDDI));
    // both structures hold MAX_DEVICE_IDENTIFIER_STRING characters
    static_assert(sizeof(pDDDI->szDriver) == sizeof(adapter.Driver));
    static_assert(sizeof(pDDDI->szDescription) == sizeof(adapter.Description));
    std::memcpy(pDDDI->szDriver, adapter.Driver, sizeof(adapter.Driver));
    std::memcpy(pDDDI->szDescription, adapter.Description, sizeof(adapter.Description));
    pDDDI->liDriverVersion = adapter.DriverVersion;
    pDDDI->dwVendorId = adapter.VendorId;
    pDDDI->dwDeviceId = adapter.DeviceId;
    pDDDI->dwSubSysId = adapter.SubSysId;
    pDDDI->dwRevision = adapter.Revision;
    pDDDI->guidDeviceIdentifier = adapter.DeviceIdentifier;
    pDDDI->dwWHQLLevel = adapter.WHQLLevel;
    return DD_OK;
  });
}

HRESULT STDMETHODCALLTYPE
DDrawInterface::StartModeTest(LPSIZE pModes, DWORD dwNumModes, DWORD dwFlags) {
  return DDrawLogged("IDirectDraw", 0, "StartModeTest", this, [&]() -> HRESULT {
    // every mode is emulated on the display's own: none needs the user to confirm it
    return DDERR_TESTFINISHED;
  });
}

HRESULT STDMETHODCALLTYPE
DDrawInterface::EvaluateMode(DWORD dwFlags, DWORD *pTimeout) {
  return DDrawLogged("IDirectDraw", 0, "EvaluateMode", this, [&]() -> HRESULT {
    return DDERR_TESTFINISHED;
  });
}

HRESULT STDMETHODCALLTYPE
DDrawInterface::CreateClipper(DWORD dwFlags, LPDIRECTDRAWCLIPPER *lplpDDClipper, IUnknown *pUnkOuter) {
  return DDrawLogged("IDirectDraw", 0, "CreateClipper", this, [&]() -> HRESULT {
    if (pUnkOuter)
      return CLASS_E_NOAGGREGATION;
    return DDrawCreateClipper(dwFlags, lplpDDClipper, true);
  });
}

HRESULT STDMETHODCALLTYPE
DDrawInterface::CreatePalette(
    DWORD dwFlags, LPPALETTEENTRY lpColorTable, LPDIRECTDRAWPALETTE *lplpDDPalette, IUnknown *pUnkOuter
) {
  return DDrawLogged("IDirectDraw", 0, "CreatePalette", this, [&]() -> HRESULT {
    if (pUnkOuter)
      return CLASS_E_NOAGGREGATION;
    if (!level_)
      return DDERR_NOCOOPERATIVELEVELSET;
    return DDrawCreatePalette(this, dwFlags, lpColorTable, lplpDDPalette);
  });
}

namespace {

// Makes a surface from a description of either size and returns the `version` interface.
template <typename Desc>
HRESULT
CreateSurfaceAs(DDrawInterface *ddraw, Desc *desc, int version, void **out, IUnknown *outer) {
  if (!out)
    return DDERR_INVALIDPARAMS;
  *out = nullptr;
  if (outer)
    return CLASS_E_NOAGGREGATION;
  if (!desc || desc->dwSize != sizeof(Desc))
    return DDERR_INVALIDPARAMS;
  DDSURFACEDESC2 desc2;
  if constexpr (std::is_same_v<Desc, DDSURFACEDESC>)
    DDrawDescToDesc2(*desc, desc2);
  else
    desc2 = *desc;
  if (DDrawTracing())
    TRACE(
        "ddraw: CreateSurface", version, " flags ", std::hex, desc2.dwFlags, " caps ", desc2.ddsCaps.dwCaps, " caps2 ",
        desc2.ddsCaps.dwCaps2, std::dec, " ", desc2.dwWidth, "x", desc2.dwHeight, " back buffers ",
        desc2.dwBackBufferCount, " bpp ", desc2.ddpfPixelFormat.dwRGBBitCount, " pf flags ", std::hex,
        desc2.ddpfPixelFormat.dwFlags, " fourcc ", desc2.ddpfPixelFormat.dwFourCC
    );
  DDrawSurface *surface = nullptr;
  HRESULT hr = DDrawSurface::create(ddraw, desc2, &surface);
  if (FAILED(hr))
    return hr;
  *out = surface->iface(version);
  surface->release();
  return DD_OK;
}

} // namespace

HRESULT STDMETHODCALLTYPE
DDrawInterface::CreateSurface(LPDDSURFACEDESC lpDDSurfaceDesc, LPDIRECTDRAWSURFACE *lplpDDSurface, IUnknown *pUnkOuter) {
  return DDrawLogged("IDirectDraw", 0, "CreateSurface", this, [&]() -> HRESULT {
    return CreateSurfaceAs(this, lpDDSurfaceDesc, 1, reinterpret_cast<void **>(lplpDDSurface), pUnkOuter);
  });
}

HRESULT STDMETHODCALLTYPE
DDrawInterface::CreateSurface(LPDDSURFACEDESC2 lpDDSurfaceDesc, LPDIRECTDRAWSURFACE4 *lplpDDSurface, IUnknown *pUnkOuter) {
  return DDrawLogged("IDirectDraw", 0, "CreateSurface", this, [&]() -> HRESULT {
    return CreateSurfaceAs(this, lpDDSurfaceDesc, 4, reinterpret_cast<void **>(lplpDDSurface), pUnkOuter);
  });
}

HRESULT STDMETHODCALLTYPE
DDrawInterface::CreateSurface(LPDDSURFACEDESC2 lpDDSurfaceDesc, LPDIRECTDRAWSURFACE7 *lplpDDSurface, IUnknown *pUnkOuter) {
  return DDrawLogged("IDirectDraw", 0, "CreateSurface", this, [&]() -> HRESULT {
    return CreateSurfaceAs(this, lpDDSurfaceDesc, 7, reinterpret_cast<void **>(lplpDDSurface), pUnkOuter);
  });
}

HRESULT STDMETHODCALLTYPE
DDrawInterface::DuplicateSurface(LPDIRECTDRAWSURFACE lpDDSurface, LPDIRECTDRAWSURFACE *lplpDupDDSurface) {
  return DDrawLogged("IDirectDraw", 0, "DuplicateSurface", this, [&]() -> HRESULT {
    ERR("ddraw: DuplicateSurface isn't handled");
    return DDERR_UNSUPPORTED;
  });
}

HRESULT STDMETHODCALLTYPE
DDrawInterface::DuplicateSurface(LPDIRECTDRAWSURFACE4 lpDDSurface, LPDIRECTDRAWSURFACE4 *lplpDupDDSurface) {
  return DDrawLogged("IDirectDraw", 0, "DuplicateSurface", this, [&]() -> HRESULT {
    ERR("ddraw: DuplicateSurface isn't handled");
    return DDERR_UNSUPPORTED;
  });
}

HRESULT STDMETHODCALLTYPE
DDrawInterface::DuplicateSurface(LPDIRECTDRAWSURFACE7 lpDDSurface, LPDIRECTDRAWSURFACE7 *lplpDupDDSurface) {
  return DDrawLogged("IDirectDraw", 0, "DuplicateSurface", this, [&]() -> HRESULT {
    ERR("ddraw: DuplicateSurface isn't handled");
    return DDERR_UNSUPPORTED;
  });
}

namespace {

// The type of a callback's first parameter: the surface interface it takes.
template <typename R, typename A, typename... Rest> A FirstArgOf(R(CALLBACK *)(A, Rest...));

// Whether an existing surface matches the fields `filter` sets.
bool
SurfaceMatches(const DDSURFACEDESC2 &have, const DDSURFACEDESC2 &filter) {
  if ((filter.dwFlags & DDSD_WIDTH) && have.dwWidth != filter.dwWidth)
    return false;
  if ((filter.dwFlags & DDSD_HEIGHT) && have.dwHeight != filter.dwHeight)
    return false;
  if ((filter.dwFlags & DDSD_CAPS) && (have.ddsCaps.dwCaps & filter.ddsCaps.dwCaps) != filter.ddsCaps.dwCaps)
    return false;
  if ((filter.dwFlags & DDSD_PIXELFORMAT) &&
      DDrawFormatToD3D9(have.ddpfPixelFormat) != DDrawFormatToD3D9(filter.ddpfPixelFormat))
    return false;
  return true;
}

} // namespace

template <typename Desc, typename Callback>
HRESULT
DDrawInterface::enumSurfaces(DWORD flags, Desc *filter, void *context, Callback callback, int version) {
  if (!callback)
    return DDERR_INVALIDPARAMS;
  if (!(flags & DDENUMSURFACES_DOESEXIST)) {
    ERR("ddraw: EnumSurfaces of surfaces that can be created isn't handled");
    return DDERR_UNSUPPORTED;
  }
  DDSURFACEDESC2 filter2 = {};
  if (filter) {
    if constexpr (std::is_same_v<Desc, DDSURFACEDESC>)
      DDrawDescToDesc2(*filter, filter2);
    else
      filter2 = *filter;
  }
  bool all = (flags & DDENUMSURFACES_ALL) || !filter;
  auto list = surfaces_;
  for (auto *surface : list) {
    DDSURFACEDESC2 have;
    surface->getDesc(have);
    if (!all && !SurfaceMatches(have, filter2))
      continue;
    Desc out;
    if constexpr (std::is_same_v<Desc, DDSURFACEDESC>)
      DDrawDesc2ToDesc(have, out);
    else
      out = have;
    using Iface = decltype(FirstArgOf(callback));
    if (callback(reinterpret_cast<Iface>(surface->iface(version)), &out, context) == DDENUMRET_CANCEL)
      break;
  }
  return DD_OK;
}

HRESULT STDMETHODCALLTYPE
DDrawInterface::EnumSurfaces(
    DWORD dwFlags, LPDDSURFACEDESC lpDDSD, LPVOID lpContext, LPDDENUMSURFACESCALLBACK lpEnumSurfacesCallback
) {
  return DDrawLogged("IDirectDraw", 0, "EnumSurfaces", this, [&]() -> HRESULT {
    return enumSurfaces(dwFlags, lpDDSD, lpContext, lpEnumSurfacesCallback, 1);
  });
}

HRESULT STDMETHODCALLTYPE
DDrawInterface::EnumSurfaces(
    DWORD dwFlags, LPDDSURFACEDESC2 lpDDSD, LPVOID lpContext, LPDDENUMSURFACESCALLBACK2 lpEnumSurfacesCallback
) {
  return DDrawLogged("IDirectDraw", 0, "EnumSurfaces", this, [&]() -> HRESULT {
    return enumSurfaces(dwFlags, lpDDSD, lpContext, lpEnumSurfacesCallback, 4);
  });
}

HRESULT STDMETHODCALLTYPE
DDrawInterface::EnumSurfaces(
    DWORD dwFlags, LPDDSURFACEDESC2 lpDDSD, LPVOID lpContext, LPDDENUMSURFACESCALLBACK7 lpEnumSurfacesCallback
) {
  return DDrawLogged("IDirectDraw", 0, "EnumSurfaces", this, [&]() -> HRESULT {
    return enumSurfaces(dwFlags, lpDDSD, lpContext, lpEnumSurfacesCallback, 7);
  });
}

HRESULT
DDrawInterface::gdiSurface(int version, void **out) {
  if (!out)
    return DDERR_INVALIDPARAMS;
  *out = nullptr;
  if (!primary_)
    return DDERR_NOTFOUND;
  *out = primary_->iface(version);
  return DD_OK;
}

HRESULT STDMETHODCALLTYPE
DDrawInterface::GetGDISurface(LPDIRECTDRAWSURFACE *lplpGDIDDSurface) {
  return DDrawLogged("IDirectDraw", 0, "GetGDISurface", this, [&]() -> HRESULT {
    return gdiSurface(1, reinterpret_cast<void **>(lplpGDIDDSurface));
  });
}

HRESULT STDMETHODCALLTYPE
DDrawInterface::GetGDISurface(LPDIRECTDRAWSURFACE4 *lplpGDIDDSurface) {
  return DDrawLogged("IDirectDraw", 0, "GetGDISurface", this, [&]() -> HRESULT {
    return gdiSurface(4, reinterpret_cast<void **>(lplpGDIDDSurface));
  });
}

HRESULT STDMETHODCALLTYPE
DDrawInterface::GetGDISurface(LPDIRECTDRAWSURFACE7 *lplpGDIDDSurface) {
  return DDrawLogged("IDirectDraw", 0, "GetGDISurface", this, [&]() -> HRESULT {
    return gdiSurface(7, reinterpret_cast<void **>(lplpGDIDDSurface));
  });
}

HRESULT STDMETHODCALLTYPE
DDrawInterface::GetSurfaceFromDC(HDC hdc, LPDIRECTDRAWSURFACE4 *pSurf) {
  return DDrawLogged("IDirectDraw", 0, "GetSurfaceFromDC", this, [&]() -> HRESULT {
    return DDrawSurfaceFromDC(hdc, pSurf);
  });
}

HRESULT STDMETHODCALLTYPE
DDrawInterface::GetSurfaceFromDC(HDC hdc, LPDIRECTDRAWSURFACE7 *pSurf) {
  return DDrawLogged("IDirectDraw", 0, "GetSurfaceFromDC", this, [&]() -> HRESULT {
    if (!pSurf)
      return DDERR_INVALIDPARAMS;
    IDirectDrawSurface4 *surface4 = nullptr;
    HRESULT hr = DDrawSurfaceFromDC(hdc, &surface4);
    if (FAILED(hr))
      return hr;
    hr = surface4->QueryInterface(__uuidof(IDirectDrawSurface7), reinterpret_cast<void **>(pSurf));
    surface4->Release();
    return hr;
  });
}

HRESULT
DDrawCreate(REFIID riid, void **ppDD, bool initialized) {
  if (!ppDD)
    return DDERR_INVALIDPARAMS;
  *ppDD = nullptr;
  Com<IDirect3D9> d3d9;
  d3d9 = Direct3DCreate9(D3D_SDK_VERSION);
  if (!d3d9)
    return DDERR_NODIRECTDRAWHW;
  d3d9->Release();
  Com<IDxvkLegacyD3DInterfaceBridge> bridge;
  if (FAILED(d3d9->QueryInterface(__uuidof(IDxvkLegacyD3DInterfaceBridge), reinterpret_cast<void **>(&bridge)))) {
    ERR("ddraw: d3d9.dll isn't DXVK's");
    return DDERR_NODIRECTDRAWHW;
  }
  bridge->SetD3DCompatibility(DxvkD3DCompatibility::DDraw);
  Com<DDrawInterface> ddraw = new DDrawInterface(d3d9, initialized);
  ddraw->Release();
  HRESULT hr = ddraw->QueryInterface(riid, ppDD);
  return SUCCEEDED(hr) ? DD_OK : DDERR_INVALIDPARAMS;
}

} // namespace dxvk
