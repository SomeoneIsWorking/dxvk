/*
 * IDirect3D7 on the DirectDraw object.
 */

#include "ddraw_log.h"
#include "d3d7_device.h"
#include "../util/com/com_guid.h"
#include "ddraw_format.h"
#include "ddraw_fvf.h"
#include "ddraw_interface.h"
#include "ddraw_surface.h"
#include "../util/log/log.h"
#include <cstring>

namespace dxvk {

namespace {

struct D3D7DeviceType {
  const GUID *guid;
  const char *description;
  const char *name;
};

// Windows' three, in its order and with its names: software, hardware, hardware transform and lighting
const D3D7DeviceType kDeviceTypes[] = {
    {&d3d7::IID_IDirect3DRGBDevice, "Microsoft Direct3D RGB Software Emulation", "RGB Emulation"},
    {&d3d7::IID_IDirect3DHALDevice, "Microsoft Direct3D Hardware acceleration through Direct3D HAL", "Direct3D HAL"},
    {&d3d7::IID_IDirect3DTnLHalDevice, "Microsoft Direct3D Hardware Transform and Lighting acceleration capable device",
     "Direct3D T&L HAL"},
};

bool
KnownDeviceType(REFCLSID type) {
  return type == d3d7::IID_IDirect3DHALDevice || type == d3d7::IID_IDirect3DTnLHalDevice ||
         type == d3d7::IID_IDirect3DRGBDevice || type == d3d7::IID_IDirect3DMMXDevice ||
         type == d3d7::IID_IDirect3DRefDevice;
}

d3d7::D3DPRIMCAPS
PrimCaps(const D3DCAPS9 &caps) {
  d3d7::D3DPRIMCAPS out = {};
  out.dwSize = sizeof(out);
  out.dwMiscCaps = caps.PrimitiveMiscCaps &
                   (D3DPMISCCAPS_MASKZ | D3DPMISCCAPS_CULLNONE | D3DPMISCCAPS_CULLCW | D3DPMISCCAPS_CULLCCW);
  out.dwRasterCaps = caps.RasterCaps;
  out.dwZCmpCaps = caps.ZCmpCaps;
  out.dwSrcBlendCaps = caps.SrcBlendCaps;
  out.dwDestBlendCaps = caps.DestBlendCaps;
  out.dwAlphaCmpCaps = caps.AlphaCmpCaps;
  out.dwShadeCaps = caps.ShadeCaps;
  out.dwTextureCaps = caps.TextureCaps;
  // the filter caps of Direct3D 1-6 sit beside d3d9's in the same field
  out.dwTextureFilterCaps = caps.TextureFilterCaps | D3DPTFILTERCAPS_NEAREST | D3DPTFILTERCAPS_LINEAR |
                            D3DPTFILTERCAPS_MIPNEAREST | D3DPTFILTERCAPS_MIPLINEAR |
                            D3DPTFILTERCAPS_LINEARMIPNEAREST | D3DPTFILTERCAPS_LINEARMIPLINEAR;
  out.dwTextureBlendCaps = D3DPTBLENDCAPS_DECAL | D3DPTBLENDCAPS_MODULATE |
                           D3DPTBLENDCAPS_DECALALPHA | D3DPTBLENDCAPS_MODULATEALPHA |
                           D3DPTBLENDCAPS_COPY | D3DPTBLENDCAPS_ADD;
  out.dwTextureAddressCaps = caps.TextureAddressCaps;
  return out;
}

} // namespace

void
D3D7DeviceDesc(IDirect3D9 *d3d9, const GUID &type, d3d7::D3DDEVICEDESC7 &desc) {
  D3DCAPS9 caps = {};
  d3d9->GetDeviceCaps(0, D3DDEVTYPE_HAL, &caps);
  std::memset(&desc, 0, sizeof(desc));
  desc.dwDevCaps = caps.DevCaps | D3DDEVCAPS_FLOATTLVERTEX | D3DDEVCAPS_DRAWPRIMTLVERTEX |
                   D3DDEVCAPS_EXECUTESYSTEMMEMORY | D3DDEVCAPS_TLVERTEXSYSTEMMEMORY |
                   D3DDEVCAPS_TEXTURESYSTEMMEMORY | D3DDEVCAPS_TEXTUREVIDEOMEMORY | D3DDEVCAPS_DRAWPRIMITIVES2 |
                   D3DDEVCAPS_DRAWPRIMITIVES2EX | D3DDEVCAPS_HWRASTERIZATION | D3DDEVCAPS_HWTRANSFORMANDLIGHT;
  if (type == d3d7::IID_IDirect3DRGBDevice)
    desc.dwDevCaps &= ~(D3DDEVCAPS_HWRASTERIZATION | D3DDEVCAPS_HWTRANSFORMANDLIGHT);
  else if (type != d3d7::IID_IDirect3DTnLHalDevice)
    desc.dwDevCaps &= ~D3DDEVCAPS_HWTRANSFORMANDLIGHT;
  desc.dpcLineCaps = PrimCaps(caps);
  desc.dpcTriCaps = PrimCaps(caps);
  desc.dwDeviceRenderBitDepth = DDBD_16 | DDBD_24 | DDBD_32;
  desc.dwDeviceZBufferBitDepth = DDBD_16 | DDBD_24 | DDBD_32;
  desc.dwMinTextureWidth = 1;
  desc.dwMinTextureHeight = 1;
  desc.dwMaxTextureWidth = caps.MaxTextureWidth;
  desc.dwMaxTextureHeight = caps.MaxTextureHeight;
  desc.dwMaxTextureRepeat = caps.MaxTextureRepeat;
  desc.dwMaxTextureAspectRatio = caps.MaxTextureAspectRatio;
  desc.dwMaxAnisotropy = caps.MaxAnisotropy;
  desc.dvGuardBandLeft = caps.GuardBandLeft;
  desc.dvGuardBandTop = caps.GuardBandTop;
  desc.dvGuardBandRight = caps.GuardBandRight;
  desc.dvGuardBandBottom = caps.GuardBandBottom;
  desc.dvExtentsAdjust = caps.ExtentsAdjust;
  desc.dwStencilCaps = caps.StencilCaps;
  desc.dwFVFCaps = caps.FVFCaps;
  desc.dwTextureOpCaps = caps.TextureOpCaps;
  desc.wMaxTextureBlendStages = WORD(caps.MaxTextureBlendStages);
  desc.wMaxSimultaneousTextures = WORD(caps.MaxSimultaneousTextures);
  desc.dwMaxActiveLights = caps.MaxActiveLights;
  desc.dvMaxVertexW = caps.MaxVertexW;
  desc.deviceGUID = type;
  desc.wMaxUserClipPlanes = WORD(caps.MaxUserClipPlanes);
  desc.wMaxVertexBlendMatrices = WORD(caps.MaxVertexBlendMatrices);
  desc.dwVertexProcessingCaps = caps.VertexProcessingCaps;
}

HRESULT STDMETHODCALLTYPE
DDrawInterface::EnumDevices(d3d7::LPD3DENUMDEVICESCALLBACK7 cb, void *ctx) {
  return DDrawLogged("IDirectDraw", 0, "EnumDevices", this, [&]() -> HRESULT {
    if (!cb)
      return DDERR_INVALIDPARAMS;
    for (auto &type : kDeviceTypes) {
      d3d7::D3DDEVICEDESC7 desc;
      D3D7DeviceDesc(d3d9_.ptr(), *type.guid, desc);
      if (cb(const_cast<char *>(type.description), const_cast<char *>(type.name), &desc, ctx) == DDENUMRET_CANCEL)
        break;
    }
    return D3D_OK;
  });
}

HRESULT STDMETHODCALLTYPE
DDrawInterface::CreateDevice(REFCLSID rclsid, IDirectDrawSurface7 *surface, d3d7::IDirect3DDevice7 **device) {
  if (DDrawTracing())
    TRACE("ddraw: CreateDevice ", str::format(rclsid), " on ", surface);
  return DDrawLogged("IDirectDraw", 0, "CreateDevice", this, [&]() -> HRESULT {
    if (!device)
      return DDERR_INVALIDPARAMS;
    *device = nullptr;
    if (!KnownDeviceType(rclsid))
      return DDERR_INVALIDPARAMS;
    auto *target = DDrawSurface::from<7>(surface);
    if (!target)
      return DDERR_INVALIDPARAMS;
    if (!(target->desc().ddsCaps.dwCaps & DDSCAPS_3DDEVICE))
      return DDERR_INVALIDCAPS;
    // the device draws in colour; an indexed surface can't be its target
    if (target->format() == D3DFMT_P8)
      return DDERR_INVALIDPIXELFORMAT;
    if (!this->device())
      return DDERR_NODIRECTDRAWHW;
    *device = new D3D7Device(this, target, rclsid);
    return D3D_OK;
  });
}

HRESULT STDMETHODCALLTYPE
DDrawInterface::CreateVertexBuffer(d3d7::D3DVERTEXBUFFERDESC *desc, d3d7::IDirect3DVertexBuffer7 **buffer, DWORD flags) {
  return DDrawLogged("IDirectDraw", 0, "CreateVertexBuffer", this, [&]() -> HRESULT {
    if (!desc || !buffer || flags)
      return DDERR_INVALIDPARAMS;
    *buffer = nullptr;
    UINT stride = DDrawFvfStride(desc->dwFVF);
    if (!stride || !desc->dwNumVertices)
      return DDERR_INVALIDPARAMS;
    *buffer = new D3D7VertexBuffer(this, *desc, stride);
    return D3D_OK;
  });
}

HRESULT STDMETHODCALLTYPE
DDrawInterface::EnumZBufferFormats(REFCLSID device_iid, d3d7::LPD3DENUMPIXELFORMATSCALLBACK cb, void *ctx) {
  return DDrawLogged("IDirectDraw", 0, "EnumZBufferFormats", this, [&]() -> HRESULT {
    if (!cb)
      return DDERR_INVALIDPARAMS;
    if (!KnownDeviceType(device_iid))
      return DDERR_INVALIDPARAMS;
    static constexpr D3DFORMAT kFormats[] = {D3DFMT_D16, D3DFMT_D24X8, D3DFMT_D24S8, D3DFMT_D32};
    for (D3DFORMAT format : kFormats) {
      if (FAILED(d3d9_->CheckDeviceFormat(
              0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, D3DUSAGE_DEPTHSTENCIL, D3DRTYPE_SURFACE, format
          )))
        continue;
      DDPIXELFORMAT pf;
      if (!DDrawFormatFromD3D9(format, pf))
        continue;
      if (cb(&pf, ctx) == DDENUMRET_CANCEL)
        break;
    }
    return D3D_OK;
  });
}

HRESULT STDMETHODCALLTYPE
DDrawInterface::EvictManagedTextures() {
  return DDrawLogged("IDirectDraw", 0, "EvictManagedTextures", this, [&]() -> HRESULT {
    return D3D_OK;
  });
}

} // namespace dxvk
