/*
 * The Direct3D 7 device and vertex buffer, on DXVK's d3d9.
 */

#include "ddraw_log.h"
#include "d3d7_device.h"
#include "../util/com/com_guid.h"
#include "ddraw_format.h"
#include "ddraw_fvf.h"
#include "ddraw_interface.h"
#include "ddraw_surface.h"
#include "../util/log/log.h"
#include <algorithm>
#include <cstring>

namespace dxvk {

namespace {

// The texture stage states Direct3D 7 has and d3d9 moved to sampler states.
D3DSAMPLERSTATETYPE
SamplerStateFor(DWORD state) {
  switch (state) {
  case d3d7::D3DTSS_ADDRESSU:
    return D3DSAMP_ADDRESSU;
  case d3d7::D3DTSS_ADDRESSV:
    return D3DSAMP_ADDRESSV;
  case d3d7::D3DTSS_BORDERCOLOR:
    return D3DSAMP_BORDERCOLOR;
  case d3d7::D3DTSS_MAGFILTER:
    return D3DSAMP_MAGFILTER;
  case d3d7::D3DTSS_MINFILTER:
    return D3DSAMP_MINFILTER;
  case d3d7::D3DTSS_MIPFILTER:
    return D3DSAMP_MIPFILTER;
  case d3d7::D3DTSS_MIPMAPLODBIAS:
    return D3DSAMP_MIPMAPLODBIAS;
  case d3d7::D3DTSS_MAXMIPLEVEL:
    return D3DSAMP_MAXMIPLEVEL;
  case d3d7::D3DTSS_MAXANISOTROPY:
    return D3DSAMP_MAXANISOTROPY;
  default:
    return D3DSAMPLERSTATETYPE(0);
  }
}

// Direct3D 7's filter values in d3d9's: D3DTFG_* for magnification, D3DTFP_* for mipmaps.
DWORD
FilterToD3D9(DWORD state, DWORD value) {
  if (state == d3d7::D3DTSS_MAGFILTER) {
    switch (value) {
    case d3d7::D3DTFG_POINT:
      return D3DTEXF_POINT;
    case d3d7::D3DTFG_ANISOTROPIC:
      return D3DTEXF_ANISOTROPIC;
    default:
      return D3DTEXF_LINEAR; // linear and both cubics
    }
  }
  if (state == d3d7::D3DTSS_MIPFILTER) {
    switch (value) {
    case d3d7::D3DTFP_POINT:
      return D3DTEXF_POINT;
    case d3d7::D3DTFP_LINEAR:
      return D3DTEXF_LINEAR;
    default:
      return D3DTEXF_NONE;
    }
  }
  return value;
}

DWORD
FilterFromD3D9(DWORD state, DWORD value) {
  if (state == d3d7::D3DTSS_MAGFILTER)
    return value == D3DTEXF_POINT ? d3d7::D3DTFG_POINT
           : value == D3DTEXF_ANISOTROPIC ? d3d7::D3DTFG_ANISOTROPIC
                                          : d3d7::D3DTFG_LINEAR;
  if (state == d3d7::D3DTSS_MIPFILTER)
    return value == D3DTEXF_POINT ? d3d7::D3DTFP_POINT : value == D3DTEXF_LINEAR ? d3d7::D3DTFP_LINEAR : d3d7::D3DTFP_NONE;
  return value;
}

// Direct3D 7's world matrices sit elsewhere in d3d9's numbering.
D3DTRANSFORMSTATETYPE
TransformToD3D9(d3d7::D3DTRANSFORMSTATETYPE state) {
  switch (state) {
  case d3d7::D3DTRANSFORMSTATE_WORLD:
    return D3DTS_WORLDMATRIX(0);
  case d3d7::D3DTRANSFORMSTATE_WORLD1:
    return D3DTS_WORLDMATRIX(1);
  case d3d7::D3DTRANSFORMSTATE_WORLD2:
    return D3DTS_WORLDMATRIX(2);
  case d3d7::D3DTRANSFORMSTATE_WORLD3:
    return D3DTS_WORLDMATRIX(3);
  default:
    return D3DTRANSFORMSTATETYPE(state);
  }
}

bool
ValidTransform(d3d7::D3DTRANSFORMSTATETYPE state) {
  return (state >= d3d7::D3DTRANSFORMSTATE_WORLD && state <= d3d7::D3DTRANSFORMSTATE_WORLD3) ||
         (state >= d3d7::D3DTRANSFORMSTATE_TEXTURE0 && state <= d3d7::D3DTRANSFORMSTATE_TEXTURE7);
}

UINT
PrimitiveCount(d3d7::D3DPRIMITIVETYPE type, DWORD count) {
  switch (type) {
  case d3d7::D3DPT_POINTLIST:
    return count;
  case d3d7::D3DPT_LINELIST:
    return count / 2;
  case d3d7::D3DPT_LINESTRIP:
    return count ? count - 1 : 0;
  case d3d7::D3DPT_TRIANGLELIST:
    return count / 3;
  case d3d7::D3DPT_TRIANGLESTRIP:
  case d3d7::D3DPT_TRIANGLEFAN:
    return count > 2 ? count - 2 : 0;
  default:
    return 0;
  }
}

// Render states Direct3D 7 has that d3d9 doesn't; d3d9 rejects them, so they're kept here.
bool
LegacyRenderState(DWORD state) {
  switch (state) {
  case d3d7::D3DRENDERSTATE_ANTIALIAS:
  case d3d7::D3DRENDERSTATE_TEXTUREPERSPECTIVE:
  case d3d7::D3DRENDERSTATE_LINEPATTERN:
  case d3d7::D3DRENDERSTATE_MONOENABLE:
  case d3d7::D3DRENDERSTATE_ROP2:
  case d3d7::D3DRENDERSTATE_PLANEMASK:
  case d3d7::D3DRENDERSTATE_ZVISIBLE:
  case d3d7::D3DRENDERSTATE_SUBPIXEL:
  case d3d7::D3DRENDERSTATE_SUBPIXELX:
  case d3d7::D3DRENDERSTATE_STIPPLEDALPHA:
  case d3d7::D3DRENDERSTATE_STIPPLEENABLE:
  case d3d7::D3DRENDERSTATE_EDGEANTIALIAS:
  case d3d7::D3DRENDERSTATE_COLORKEYENABLE:
  case d3d7::D3DRENDERSTATE_FLUSHBATCH:
  case d3d7::D3DRENDERSTATE_TRANSLUCENTSORTINDEPENDENT:
  case d3d7::D3DRENDERSTATE_EXTENTS:
  case d3d7::D3DRENDERSTATE_COLORKEYBLENDENABLE:
  case d3d7::D3DRENDERSTATE_TEXTUREHANDLE:
  case d3d7::D3DRENDERSTATE_TEXTUREMAG:
  case d3d7::D3DRENDERSTATE_TEXTUREMIN:
  case d3d7::D3DRENDERSTATE_TEXTUREMAPBLEND:
    return true;
  default:
    return state >= d3d7::D3DRENDERSTATE_STIPPLEPATTERN00 && state <= d3d7::D3DRENDERSTATE_STIPPLEPATTERN31;
  }
}

} // namespace

/* ---- device ---- */

D3D7Device::D3D7Device(DDrawInterface *ddraw, DDrawSurface *target, const GUID &type)
    : ddraw_(ddraw), target_(target), type_(type) {
  static_cast<IDirectDraw7 *>(ddraw_)->AddRef();
  target_->addRef();
  legacy_states_[d3d7::D3DRENDERSTATE_TEXTUREPERSPECTIVE] = TRUE;
  legacy_states_[d3d7::D3DRENDERSTATE_PLANEMASK] = 0xffffffff;
  legacy_states_[d3d7::D3DRENDERSTATE_SUBPIXEL] = TRUE;
  auto *device = core();
  bindTargets();
  // Direct3D 7 starts with the viewport on the whole target and depth testing on when it has a z-buffer
  D3DVIEWPORT9 viewport = {0, 0, target_->desc().dwWidth, target_->desc().dwHeight, 0.0f, 1.0f};
  device->SetViewport(&viewport);
  device->SetRenderState(D3DRS_ZENABLE, target_->depthAttached() ? D3DZB_TRUE : D3DZB_FALSE);
}

D3D7Device::~D3D7Device() {
  for (auto *&texture : textures_) {
    if (texture)
      texture->release();
    texture = nullptr;
  }
  state_blocks_.clear();
  declarations_.clear();
  target_->release();
  static_cast<IDirectDraw7 *>(ddraw_)->Release();
}

IDirect3DDevice9 *
D3D7Device::core() const {
  return ddraw_->device();
}

void
D3D7Device::bindTargets() {
  auto *device = core();
  IDirect3DSurface9 *color = target_->core();
  DDrawSurface *zbuffer = target_->depthAttached();
  IDirect3DSurface9 *depth = zbuffer ? zbuffer->core() : nullptr;
  if (color != bound_color_) {
    // d3d9 puts the viewport on the whole new target; Direct3D 7 keeps it
    D3DVIEWPORT9 viewport;
    device->GetViewport(&viewport);
    device->SetRenderTarget(0, color);
    device->SetViewport(&viewport);
    bound_color_ = color;
  }
  if (depth != bound_depth_) {
    device->SetDepthStencilSurface(depth);
    bound_depth_ = depth;
  }
}

UINT
D3D7Device::useFVF(DWORD fvf) {
  UINT stride = DDrawFvfStride(fvf);
  if (!stride)
    return 0;
  if (!(fvf & D3DFVF_RESERVED1)) {
    core()->SetFVF(fvf);
    return stride;
  }
  // D3DFVF_RESERVED1 is a padding DWORD after the position where d3d9 reads a point size
  auto found = declarations_.find(fvf);
  if (found == declarations_.end()) {
    std::vector<D3DVERTEXELEMENT9> elements;
    if (!DDrawFvfElements(core(), fvf, elements))
      return 0;
    elements.erase(
        std::remove_if(
            elements.begin(), elements.end(), [](const D3DVERTEXELEMENT9 &e) { return e.Usage == D3DDECLUSAGE_PSIZE; }
        ),
        elements.end()
    );
    elements.push_back(D3DDECL_END());
    IDirect3DVertexDeclaration9 *decl = nullptr;
    if (FAILED(core()->CreateVertexDeclaration(elements.data(), &decl)))
      return 0;
    found = declarations_.emplace(fvf, decl).first;
    decl->Release();
  }
  core()->SetVertexDeclaration(found->second.ptr());
  return stride;
}

void
D3D7Device::drawn() {
  if (target_->isPrimary())
    ddraw_->presentPrimary();
}

HRESULT STDMETHODCALLTYPE
D3D7Device::QueryInterface(REFIID riid, void **ppvObject) {
  return DDrawLogged("IDirect3DDevice7", 0, "QueryInterface", this, [&]() -> HRESULT {
    if (!ppvObject)
      return E_POINTER;
    *ppvObject = nullptr;
    if (riid != __uuidof(IUnknown) && riid != __uuidof(d3d7::IDirect3DDevice7)) {
      WARN("ddraw: device QueryInterface for an unknown interface ", str::format(riid));
      return E_NOINTERFACE;
    }
    AddRef();
    *ppvObject = static_cast<d3d7::IDirect3DDevice7 *>(this);
    return S_OK;
  });
}

HRESULT STDMETHODCALLTYPE
D3D7Device::GetCaps(d3d7::D3DDEVICEDESC7 *desc) {
  return DDrawLogged("IDirect3DDevice7", 0, "GetCaps", this, [&]() -> HRESULT {
    if (!desc)
      return DDERR_INVALIDPARAMS;
    D3D7DeviceDesc(ddraw_->d3d9(), type_, *desc);
    return D3D_OK;
  });
}

HRESULT STDMETHODCALLTYPE
D3D7Device::EnumTextureFormats(d3d7::LPD3DENUMPIXELFORMATSCALLBACK cb, void *ctx) {
  return DDrawLogged("IDirect3DDevice7", 0, "EnumTextureFormats", this, [&]() -> HRESULT {
    if (!cb)
      return DDERR_INVALIDPARAMS;
    static constexpr D3DFORMAT kFormats[] = {
        D3DFMT_X1R5G5B5, D3DFMT_A1R5G5B5, D3DFMT_A4R4G4B4, D3DFMT_R5G6B5, D3DFMT_X8R8G8B8, D3DFMT_A8R8G8B8,
        D3DFMT_L8,       D3DFMT_A8L8,     D3DFMT_DXT1,     D3DFMT_DXT2,   D3DFMT_DXT3,     D3DFMT_DXT4,
        D3DFMT_DXT5,
    };
    for (D3DFORMAT format : kFormats) {
      if (FAILED(ddraw_->d3d9()->CheckDeviceFormat(0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, 0, D3DRTYPE_TEXTURE, format)))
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
D3D7Device::BeginScene() {
  return DDrawLogged("IDirect3DDevice7", 0, "BeginScene", this, [&]() -> HRESULT {
    return core()->BeginScene();
  });
}

HRESULT STDMETHODCALLTYPE
D3D7Device::EndScene() {
  return DDrawLogged("IDirect3DDevice7", 0, "EndScene", this, [&]() -> HRESULT {
    HRESULT hr = core()->EndScene();
    if (SUCCEEDED(hr))
      drawn();
    return hr;
  });
}

HRESULT STDMETHODCALLTYPE
D3D7Device::GetDirect3D(d3d7::IDirect3D7 **d3d) {
  return DDrawLogged("IDirect3DDevice7", 0, "GetDirect3D", this, [&]() -> HRESULT {
    if (!d3d)
      return DDERR_INVALIDPARAMS;
    *d3d = static_cast<d3d7::IDirect3D7 *>(ddraw_);
    (*d3d)->AddRef();
    return D3D_OK;
  });
}

HRESULT STDMETHODCALLTYPE
D3D7Device::SetRenderTarget(IDirectDrawSurface7 *surface, DWORD flags) {
  return DDrawLogged("IDirect3DDevice7", 0, "SetRenderTarget", this, [&]() -> HRESULT {
    auto *target = DDrawSurface::from<7>(surface);
    if (!target || !(target->desc().ddsCaps.dwCaps & DDSCAPS_3DDEVICE))
      return DDERR_INVALIDCAPS;
    if (target == target_)
      return D3D_OK;
    target->addRef();
    target_->release();
    target_ = target;
    bindTargets();
    return D3D_OK;
  });
}

HRESULT STDMETHODCALLTYPE
D3D7Device::GetRenderTarget(IDirectDrawSurface7 **surface) {
  return DDrawLogged("IDirect3DDevice7", 0, "GetRenderTarget", this, [&]() -> HRESULT {
    if (!surface)
      return DDERR_INVALIDPARAMS;
    *surface = static_cast<IDirectDrawSurface7 *>(target_->iface(7));
    (*surface)->AddRef();
    return D3D_OK;
  });
}

HRESULT STDMETHODCALLTYPE
D3D7Device::Clear(DWORD count, d3d7::D3DRECT *rects, DWORD flags, D3DCOLOR color, d3d7::D3DVALUE z, DWORD stencil) {
  return DDrawLogged("IDirect3DDevice7", 0, "Clear", this, [&]() -> HRESULT {
    if (count && !rects)
      return DDERR_INVALIDPARAMS;
    bindTargets();
    if ((flags & (D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL)) && !bound_depth_)
      return D3DERR_ZBUFFER_NOTPRESENT;
    static_assert(sizeof(d3d7::D3DRECT) == sizeof(::D3DRECT));
    return core()->Clear(count, reinterpret_cast<const ::D3DRECT *>(rects), flags, color, z, stencil);
  });
}

HRESULT STDMETHODCALLTYPE
D3D7Device::SetTransform(d3d7::D3DTRANSFORMSTATETYPE state, d3d7::D3DMATRIX *matrix) {
  return DDrawLogged("IDirect3DDevice7", 0, "SetTransform", this, [&]() -> HRESULT {
    if (!matrix || !ValidTransform(state))
      return DDERR_INVALIDPARAMS;
    static_assert(sizeof(d3d7::D3DMATRIX) == sizeof(::D3DMATRIX));
    return core()->SetTransform(TransformToD3D9(state), reinterpret_cast<const ::D3DMATRIX *>(matrix));
  });
}

HRESULT STDMETHODCALLTYPE
D3D7Device::GetTransform(d3d7::D3DTRANSFORMSTATETYPE state, d3d7::D3DMATRIX *matrix) {
  return DDrawLogged("IDirect3DDevice7", 0, "GetTransform", this, [&]() -> HRESULT {
    if (!matrix || !ValidTransform(state))
      return DDERR_INVALIDPARAMS;
    return core()->GetTransform(TransformToD3D9(state), reinterpret_cast<::D3DMATRIX *>(matrix));
  });
}

HRESULT STDMETHODCALLTYPE
D3D7Device::MultiplyTransform(d3d7::D3DTRANSFORMSTATETYPE state, d3d7::D3DMATRIX *matrix) {
  return DDrawLogged("IDirect3DDevice7", 0, "MultiplyTransform", this, [&]() -> HRESULT {
    if (!matrix || !ValidTransform(state))
      return DDERR_INVALIDPARAMS;
    return core()->MultiplyTransform(TransformToD3D9(state), reinterpret_cast<const ::D3DMATRIX *>(matrix));
  });
}

HRESULT STDMETHODCALLTYPE
D3D7Device::SetViewport(d3d7::D3DVIEWPORT7 *data) {
  return DDrawLogged("IDirect3DDevice7", 0, "SetViewport", this, [&]() -> HRESULT {
    if (!data)
      return DDERR_INVALIDPARAMS;
    static_assert(sizeof(d3d7::D3DVIEWPORT7) == sizeof(D3DVIEWPORT9));
    bindTargets();
    if (data->dwX + data->dwWidth > target_->desc().dwWidth || data->dwY + data->dwHeight > target_->desc().dwHeight)
      return DDERR_INVALIDPARAMS;
    return core()->SetViewport(reinterpret_cast<const D3DVIEWPORT9 *>(data));
  });
}

HRESULT STDMETHODCALLTYPE
D3D7Device::GetViewport(d3d7::D3DVIEWPORT7 *data) {
  return DDrawLogged("IDirect3DDevice7", 0, "GetViewport", this, [&]() -> HRESULT {
    if (!data)
      return DDERR_INVALIDPARAMS;
    return core()->GetViewport(reinterpret_cast<D3DVIEWPORT9 *>(data));
  });
}

HRESULT STDMETHODCALLTYPE
D3D7Device::SetMaterial(d3d7::D3DMATERIAL7 *data) {
  return DDrawLogged("IDirect3DDevice7", 0, "SetMaterial", this, [&]() -> HRESULT {
    if (!data)
      return DDERR_INVALIDPARAMS;
    static_assert(sizeof(d3d7::D3DMATERIAL7) == sizeof(D3DMATERIAL9));
    return core()->SetMaterial(reinterpret_cast<const D3DMATERIAL9 *>(data));
  });
}

HRESULT STDMETHODCALLTYPE
D3D7Device::GetMaterial(d3d7::D3DMATERIAL7 *data) {
  return DDrawLogged("IDirect3DDevice7", 0, "GetMaterial", this, [&]() -> HRESULT {
    if (!data)
      return DDERR_INVALIDPARAMS;
    return core()->GetMaterial(reinterpret_cast<D3DMATERIAL9 *>(data));
  });
}

HRESULT STDMETHODCALLTYPE
D3D7Device::SetLight(DWORD idx, d3d7::D3DLIGHT7 *data) {
  return DDrawLogged("IDirect3DDevice7", 0, "SetLight", this, [&]() -> HRESULT {
    if (!data || data->dltType < d3d7::D3DLIGHT_POINT || data->dltType > d3d7::D3DLIGHT_DIRECTIONAL)
      return DDERR_INVALIDPARAMS;
    static_assert(sizeof(d3d7::D3DLIGHT7) == sizeof(D3DLIGHT9));
    return core()->SetLight(idx, reinterpret_cast<const D3DLIGHT9 *>(data));
  });
}

HRESULT STDMETHODCALLTYPE
D3D7Device::GetLight(DWORD idx, d3d7::D3DLIGHT7 *data) {
  return DDrawLogged("IDirect3DDevice7", 0, "GetLight", this, [&]() -> HRESULT {
    if (!data)
      return DDERR_INVALIDPARAMS;
    return core()->GetLight(idx, reinterpret_cast<D3DLIGHT9 *>(data)) == D3D_OK ? D3D_OK : DDERR_INVALIDPARAMS;
  });
}

HRESULT STDMETHODCALLTYPE
D3D7Device::SetRenderState(d3d7::D3DRENDERSTATETYPE state, DWORD value) {
  return DDrawLogged("IDirect3DDevice7", 0, "SetRenderState", this, [&]() -> HRESULT {
    if (state < 1 || state > d3d7::D3DRENDERSTATE_CLIPPLANEENABLE)
      return DDERR_INVALIDPARAMS;
    auto *device = core();
    switch (state) {
    case d3d7::D3DRENDERSTATE_TEXTUREADDRESS:
      device->SetSamplerState(0, D3DSAMP_ADDRESSU, value);
      return device->SetSamplerState(0, D3DSAMP_ADDRESSV, value);
    case d3d7::D3DRENDERSTATE_TEXTUREADDRESSU:
      return device->SetSamplerState(0, D3DSAMP_ADDRESSU, value);
    case d3d7::D3DRENDERSTATE_TEXTUREADDRESSV:
      return device->SetSamplerState(0, D3DSAMP_ADDRESSV, value);
    case d3d7::D3DRENDERSTATE_BORDERCOLOR:
      return device->SetSamplerState(0, D3DSAMP_BORDERCOLOR, value);
    case d3d7::D3DRENDERSTATE_MIPMAPLODBIAS:
      return device->SetSamplerState(0, D3DSAMP_MIPMAPLODBIAS, value);
    case d3d7::D3DRENDERSTATE_ANISOTROPY:
      return device->SetSamplerState(0, D3DSAMP_MAXANISOTROPY, value);
    case d3d7::D3DRENDERSTATE_WRAPU:
    case d3d7::D3DRENDERSTATE_WRAPV: {
      DWORD wrap = 0;
      device->GetRenderState(D3DRS_WRAP0, &wrap);
      DWORD bit = state == d3d7::D3DRENDERSTATE_WRAPU ? D3DWRAP_U : D3DWRAP_V;
      return device->SetRenderState(D3DRS_WRAP0, value ? (wrap | bit) : (wrap & ~bit));
    }
    case d3d7::D3DRENDERSTATE_ZBIAS: {
      // 0-16, larger pulls nearer; Wine's scale
      legacy_states_[state] = value;
      float bias = -float(value) * 0.000005f;
      DWORD bits;
      std::memcpy(&bits, &bias, sizeof(bits));
      return device->SetRenderState(D3DRS_DEPTHBIAS, bits);
    }
    default:
      break;
    }
    if (LegacyRenderState(state)) {
      legacy_states_[state] = value;
      return D3D_OK;
    }
    return device->SetRenderState(D3DRENDERSTATETYPE(state), value);
  });
}

HRESULT STDMETHODCALLTYPE
D3D7Device::GetRenderState(d3d7::D3DRENDERSTATETYPE state, LPDWORD value) {
  return DDrawLogged("IDirect3DDevice7", 0, "GetRenderState", this, [&]() -> HRESULT {
    if (!value || state < 1 || state > d3d7::D3DRENDERSTATE_CLIPPLANEENABLE)
      return DDERR_INVALIDPARAMS;
    auto *device = core();
    switch (state) {
    case d3d7::D3DRENDERSTATE_TEXTUREADDRESS:
    case d3d7::D3DRENDERSTATE_TEXTUREADDRESSU:
      return device->GetSamplerState(0, D3DSAMP_ADDRESSU, value);
    case d3d7::D3DRENDERSTATE_TEXTUREADDRESSV:
      return device->GetSamplerState(0, D3DSAMP_ADDRESSV, value);
    case d3d7::D3DRENDERSTATE_BORDERCOLOR:
      return device->GetSamplerState(0, D3DSAMP_BORDERCOLOR, value);
    case d3d7::D3DRENDERSTATE_MIPMAPLODBIAS:
      return device->GetSamplerState(0, D3DSAMP_MIPMAPLODBIAS, value);
    case d3d7::D3DRENDERSTATE_ANISOTROPY:
      return device->GetSamplerState(0, D3DSAMP_MAXANISOTROPY, value);
    case d3d7::D3DRENDERSTATE_WRAPU:
    case d3d7::D3DRENDERSTATE_WRAPV: {
      DWORD wrap = 0;
      device->GetRenderState(D3DRS_WRAP0, &wrap);
      *value = (wrap & (state == d3d7::D3DRENDERSTATE_WRAPU ? D3DWRAP_U : D3DWRAP_V)) ? TRUE : FALSE;
      return D3D_OK;
    }
    case d3d7::D3DRENDERSTATE_ZBIAS:
      *value = legacy_states_[state];
      return D3D_OK;
    default:
      break;
    }
    if (LegacyRenderState(state)) {
      *value = legacy_states_[state];
      return D3D_OK;
    }
    return device->GetRenderState(D3DRENDERSTATETYPE(state), value);
  });
}

HRESULT STDMETHODCALLTYPE
D3D7Device::BeginStateBlock() {
  return DDrawLogged("IDirect3DDevice7", 0, "BeginStateBlock", this, [&]() -> HRESULT {
    return core()->BeginStateBlock();
  });
}

HRESULT STDMETHODCALLTYPE
D3D7Device::EndStateBlock(LPDWORD handle) {
  return DDrawLogged("IDirect3DDevice7", 0, "EndStateBlock", this, [&]() -> HRESULT {
    if (!handle)
      return DDERR_INVALIDPARAMS;
    IDirect3DStateBlock9 *block = nullptr;
    HRESULT hr = core()->EndStateBlock(&block);
    if (FAILED(hr))
      return hr;
    state_blocks_.emplace_back(block);
    block->Release();
    *handle = DWORD(state_blocks_.size());
    return D3D_OK;
  });
}

HRESULT STDMETHODCALLTYPE
D3D7Device::CreateStateBlock(d3d7::D3DSTATEBLOCKTYPE type, LPDWORD handle) {
  return DDrawLogged("IDirect3DDevice7", 0, "CreateStateBlock", this, [&]() -> HRESULT {
    if (!handle)
      return DDERR_INVALIDPARAMS;
    IDirect3DStateBlock9 *block = nullptr;
    HRESULT hr = core()->CreateStateBlock(D3DSTATEBLOCKTYPE(type), &block);
    if (FAILED(hr))
      return hr;
    state_blocks_.emplace_back(block);
    block->Release();
    *handle = DWORD(state_blocks_.size());
    return D3D_OK;
  });
}

HRESULT STDMETHODCALLTYPE
D3D7Device::ApplyStateBlock(DWORD handle) {
  return DDrawLogged("IDirect3DDevice7", 0, "ApplyStateBlock", this, [&]() -> HRESULT {
    if (!handle || handle > state_blocks_.size() || !state_blocks_[handle - 1])
      return D3DERR_INVALIDSTATEBLOCK;
    return state_blocks_[handle - 1]->Apply();
  });
}

HRESULT STDMETHODCALLTYPE
D3D7Device::CaptureStateBlock(DWORD handle) {
  return DDrawLogged("IDirect3DDevice7", 0, "CaptureStateBlock", this, [&]() -> HRESULT {
    if (!handle || handle > state_blocks_.size() || !state_blocks_[handle - 1])
      return D3DERR_INVALIDSTATEBLOCK;
    return state_blocks_[handle - 1]->Capture();
  });
}

HRESULT STDMETHODCALLTYPE
D3D7Device::DeleteStateBlock(DWORD handle) {
  return DDrawLogged("IDirect3DDevice7", 0, "DeleteStateBlock", this, [&]() -> HRESULT {
    if (!handle || handle > state_blocks_.size() || !state_blocks_[handle - 1])
      return D3DERR_INVALIDSTATEBLOCK;
    state_blocks_[handle - 1] = nullptr;
    return D3D_OK;
  });
}

HRESULT STDMETHODCALLTYPE
D3D7Device::PreLoad(IDirectDrawSurface7 *surface) {
  return DDrawLogged("IDirect3DDevice7", 0, "PreLoad", this, [&]() -> HRESULT {
    return D3D_OK;
  });
}

HRESULT
D3D7Device::draw(d3d7::D3DPRIMITIVETYPE type, DWORD fvf, const void *vertices, DWORD vertex_count) {
  if (!vertices)
    return DDERR_INVALIDPARAMS;
  UINT primitives = PrimitiveCount(type, vertex_count);
  if (!primitives)
    return D3D_OK;
  bindTargets();
  UINT stride = useFVF(fvf);
  if (!stride)
    return DDERR_INVALIDPARAMS;
  return core()->DrawPrimitiveUP(D3DPRIMITIVETYPE(type), primitives, vertices, stride);
}

HRESULT
D3D7Device::drawIndexed(
    d3d7::D3DPRIMITIVETYPE type, DWORD fvf, const void *vertices, DWORD vertex_count, const WORD *indices,
    DWORD index_count
) {
  if (!vertices || !indices)
    return DDERR_INVALIDPARAMS;
  UINT primitives = PrimitiveCount(type, index_count);
  if (!primitives)
    return D3D_OK;
  bindTargets();
  UINT stride = useFVF(fvf);
  if (!stride)
    return DDERR_INVALIDPARAMS;
  return core()->DrawIndexedPrimitiveUP(
      D3DPRIMITIVETYPE(type), 0, vertex_count, primitives, indices, D3DFMT_INDEX16, vertices, stride
  );
}

HRESULT STDMETHODCALLTYPE
D3D7Device::DrawPrimitive(
    d3d7::D3DPRIMITIVETYPE type, DWORD fvf, void *vertices, DWORD vertex_count, DWORD flags
) {
  return DDrawLogged("IDirect3DDevice7", 0, "DrawPrimitive", this, [&]() -> HRESULT {
    return draw(type, fvf, vertices, vertex_count);
  });
}

HRESULT STDMETHODCALLTYPE
D3D7Device::DrawIndexedPrimitive(
    d3d7::D3DPRIMITIVETYPE type, DWORD fvf, void *vertices, DWORD vertex_count, WORD *indices, DWORD index_count,
    DWORD flags
) {
  return DDrawLogged("IDirect3DDevice7", 0, "DrawIndexedPrimitive", this, [&]() -> HRESULT {
    return drawIndexed(type, fvf, vertices, vertex_count, indices, index_count);
  });
}

HRESULT STDMETHODCALLTYPE
D3D7Device::SetClipStatus(d3d7::D3DCLIPSTATUS *clip_status) {
  return DDrawLogged("IDirect3DDevice7", 0, "SetClipStatus", this, [&]() -> HRESULT {
    return D3D_OK;
  });
}

HRESULT STDMETHODCALLTYPE
D3D7Device::GetClipStatus(d3d7::D3DCLIPSTATUS *clip_status) {
  return DDrawLogged("IDirect3DDevice7", 0, "GetClipStatus", this, [&]() -> HRESULT {
    if (!clip_status)
      return DDERR_INVALIDPARAMS;
    std::memset(clip_status, 0, sizeof(*clip_status));
    return D3D_OK;
  });
}

namespace {

// Interleaves strided vertex data into the FVF's vertex layout.
bool
PackStrided(
    IDirect3DDevice9 *device, DWORD fvf, const d3d7::D3DDRAWPRIMITIVESTRIDEDDATA &data, DWORD count,
    std::vector<uint8_t> &out
) {
  std::vector<D3DVERTEXELEMENT9> elements;
  UINT stride = DDrawFvfStride(fvf);
  if (!stride || !DDrawFvfElements(device, fvf, elements))
    return false;
  out.assign(size_t(stride) * count, 0);
  for (auto &e : elements) {
    const d3d7::D3DDP_PTRSTRIDE *source = nullptr;
    switch (e.Usage) {
    case D3DDECLUSAGE_POSITION:
    case D3DDECLUSAGE_POSITIONT:
      source = &data.position;
      break;
    case D3DDECLUSAGE_NORMAL:
      source = &data.normal;
      break;
    case D3DDECLUSAGE_COLOR:
      source = e.UsageIndex ? &data.specular : &data.diffuse;
      break;
    case D3DDECLUSAGE_TEXCOORD:
      source = &data.textureCoords[e.UsageIndex];
      break;
    default:
      break; // blend weights and the like have no strided source
    }
    if (!source || !source->lpvData)
      continue;
    uint32_t size = DDrawDeclTypeSize(e.Type);
    for (DWORD i = 0; i < count; i++)
      std::memcpy(
          out.data() + size_t(i) * stride + e.Offset,
          static_cast<const uint8_t *>(source->lpvData) + size_t(i) * source->dwStride, size
      );
  }
  return true;
}

} // namespace

HRESULT STDMETHODCALLTYPE
D3D7Device::DrawPrimitiveStrided(
    d3d7::D3DPRIMITIVETYPE type, DWORD fvf, d3d7::D3DDRAWPRIMITIVESTRIDEDDATA *data, DWORD vertex_count, DWORD flags
) {
  return DDrawLogged("IDirect3DDevice7", 0, "DrawPrimitiveStrided", this, [&]() -> HRESULT {
    std::vector<uint8_t> packed;
    if (!data || !PackStrided(core(), fvf, *data, vertex_count, packed))
      return DDERR_INVALIDPARAMS;
    return draw(type, fvf, packed.data(), vertex_count);
  });
}

HRESULT STDMETHODCALLTYPE
D3D7Device::DrawIndexedPrimitiveStrided(
    d3d7::D3DPRIMITIVETYPE type, DWORD fvf, d3d7::D3DDRAWPRIMITIVESTRIDEDDATA *data, DWORD vertex_count,
    WORD *indices, DWORD index_count, DWORD flags
) {
  return DDrawLogged("IDirect3DDevice7", 0, "DrawIndexedPrimitiveStrided", this, [&]() -> HRESULT {
    std::vector<uint8_t> packed;
    if (!data || !PackStrided(core(), fvf, *data, vertex_count, packed))
      return DDERR_INVALIDPARAMS;
    return drawIndexed(type, fvf, packed.data(), vertex_count, indices, index_count);
  });
}

HRESULT STDMETHODCALLTYPE
D3D7Device::DrawPrimitiveVB(
    d3d7::D3DPRIMITIVETYPE type, d3d7::IDirect3DVertexBuffer7 *vb, DWORD start_vertex, DWORD vertex_count,
    DWORD flags
) {
  return DDrawLogged("IDirect3DDevice7", 0, "DrawPrimitiveVB", this, [&]() -> HRESULT {
    auto *buffer = static_cast<D3D7VertexBuffer *>(vb);
    if (!buffer || start_vertex + vertex_count > buffer->vertexCount())
      return DDERR_INVALIDPARAMS;
    return draw(type, buffer->fvf(), buffer->vertices(start_vertex), vertex_count);
  });
}

HRESULT STDMETHODCALLTYPE
D3D7Device::DrawIndexedPrimitiveVB(
    d3d7::D3DPRIMITIVETYPE type, d3d7::IDirect3DVertexBuffer7 *vb, DWORD start_vertex, DWORD vertex_count,
    WORD *indices, DWORD index_count, DWORD flags
) {
  return DDrawLogged("IDirect3DDevice7", 0, "DrawIndexedPrimitiveVB", this, [&]() -> HRESULT {
    auto *buffer = static_cast<D3D7VertexBuffer *>(vb);
    if (!buffer || start_vertex + vertex_count > buffer->vertexCount())
      return DDERR_INVALIDPARAMS;
    return drawIndexed(type, buffer->fvf(), buffer->vertices(start_vertex), vertex_count, indices, index_count);
  });
}

HRESULT STDMETHODCALLTYPE
D3D7Device::ComputeSphereVisibility(
    ::D3DVECTOR *centers, d3d7::D3DVALUE *radii, DWORD sphere_count, DWORD flags, DWORD *ret
) {
  return DDrawLogged("IDirect3DDevice7", 0, "ComputeSphereVisibility", this, [&]() -> HRESULT {
    ERR("ddraw: ComputeSphereVisibility isn't handled");
    return DDERR_UNSUPPORTED;
  });
}

HRESULT STDMETHODCALLTYPE
D3D7Device::GetTexture(DWORD stage, IDirectDrawSurface7 **surface) {
  return DDrawLogged("IDirect3DDevice7", 0, "GetTexture", this, [&]() -> HRESULT {
    if (!surface || stage >= 8)
      return DDERR_INVALIDPARAMS;
    *surface = textures_[stage] ? static_cast<IDirectDrawSurface7 *>(textures_[stage]->iface(7)) : nullptr;
    if (*surface)
      (*surface)->AddRef();
    return D3D_OK;
  });
}

HRESULT STDMETHODCALLTYPE
D3D7Device::SetTexture(DWORD stage, IDirectDrawSurface7 *surface) {
  return DDrawLogged("IDirect3DDevice7", 0, "SetTexture", this, [&]() -> HRESULT {
    if (stage >= 8)
      return DDERR_INVALIDPARAMS;
    auto *texture = DDrawSurface::from<7>(surface);
    if (texture && !texture->coreTexture()) {
      ERR("ddraw: SetTexture with a surface that isn't a texture's top level");
      return DDERR_INVALIDPARAMS;
    }
    HRESULT hr = core()->SetTexture(stage, texture ? texture->coreTexture() : nullptr);
    if (FAILED(hr))
      return hr;
    if (texture)
      texture->addRef();
    if (textures_[stage])
      textures_[stage]->release();
    textures_[stage] = texture;
    return D3D_OK;
  });
}

HRESULT STDMETHODCALLTYPE
D3D7Device::GetTextureStageState(DWORD stage, d3d7::D3DTEXTURESTAGESTATETYPE state, LPDWORD value) {
  return DDrawLogged("IDirect3DDevice7", 0, "GetTextureStageState", this, [&]() -> HRESULT {
    if (!value || stage >= 8 || state < d3d7::D3DTSS_COLOROP || state > d3d7::D3DTSS_TEXTURETRANSFORMFLAGS)
      return DDERR_INVALIDPARAMS;
    if (D3DSAMPLERSTATETYPE sampler = SamplerStateFor(state)) {
      HRESULT hr = core()->GetSamplerState(stage, sampler, value);
      *value = FilterFromD3D9(state, *value);
      return hr;
    }
    if (state == d3d7::D3DTSS_ADDRESS)
      return core()->GetSamplerState(stage, D3DSAMP_ADDRESSU, value);
    return core()->GetTextureStageState(stage, D3DTEXTURESTAGESTATETYPE(state), value);
  });
}

HRESULT STDMETHODCALLTYPE
D3D7Device::SetTextureStageState(DWORD stage, d3d7::D3DTEXTURESTAGESTATETYPE state, DWORD value) {
  return DDrawLogged("IDirect3DDevice7", 0, "SetTextureStageState", this, [&]() -> HRESULT {
    if (stage >= 8 || state < d3d7::D3DTSS_COLOROP || state > d3d7::D3DTSS_TEXTURETRANSFORMFLAGS)
      return DDERR_INVALIDPARAMS;
    if (D3DSAMPLERSTATETYPE sampler = SamplerStateFor(state))
      return core()->SetSamplerState(stage, sampler, FilterToD3D9(state, value));
    if (state == d3d7::D3DTSS_ADDRESS) {
      core()->SetSamplerState(stage, D3DSAMP_ADDRESSU, value);
      return core()->SetSamplerState(stage, D3DSAMP_ADDRESSV, value);
    }
    return core()->SetTextureStageState(stage, D3DTEXTURESTAGESTATETYPE(state), value);
  });
}

HRESULT STDMETHODCALLTYPE
D3D7Device::ValidateDevice(LPDWORD passes) {
  return DDrawLogged("IDirect3DDevice7", 0, "ValidateDevice", this, [&]() -> HRESULT {
    if (passes)
      *passes = 1;
    return D3D_OK;
  });
}

HRESULT STDMETHODCALLTYPE
D3D7Device::Load(
    IDirectDrawSurface7 *dst_surface, POINT *dst_point, IDirectDrawSurface7 *src_surface, RECT *src_rect, DWORD flags
) {
  return DDrawLogged("IDirect3DDevice7", 0, "Load", this, [&]() -> HRESULT {
    auto *dst = DDrawSurface::from<7>(dst_surface);
    auto *src = DDrawSurface::from<7>(src_surface);
    if (!dst || !src)
      return DDERR_INVALIDPARAMS;
    RECT whole = {0, 0, LONG(src->desc().dwWidth), LONG(src->desc().dwHeight)};
    RECT from = src_rect ? *src_rect : whole;
    POINT at = dst_point ? *dst_point : POINT{0, 0};
    // each mip level takes the same part of the source, halved per level
    while (dst && src) {
      RECT to = {at.x, at.y, at.x + (from.right - from.left), at.y + (from.bottom - from.top)};
      HRESULT hr = dst->blt(&to, src, &from, DDBLT_WAIT, nullptr);
      if (FAILED(hr))
        return hr;
      dst = dst->nextLevel();
      src = src->nextLevel();
      from = {from.left / 2, from.top / 2, std::max(from.right / 2, from.left / 2 + 1),
              std::max(from.bottom / 2, from.top / 2 + 1)};
      at = {at.x / 2, at.y / 2};
    }
    return D3D_OK;
  });
}

HRESULT STDMETHODCALLTYPE
D3D7Device::LightEnable(DWORD index, WINBOOL enable) {
  return DDrawLogged("IDirect3DDevice7", 0, "LightEnable", this, [&]() -> HRESULT {
    return core()->LightEnable(index, enable);
  });
}

HRESULT STDMETHODCALLTYPE
D3D7Device::GetLightEnable(DWORD index, WINBOOL *enable) {
  return DDrawLogged("IDirect3DDevice7", 0, "GetLightEnable", this, [&]() -> HRESULT {
    if (!enable)
      return DDERR_INVALIDPARAMS;
    return core()->GetLightEnable(index, enable) == D3D_OK ? D3D_OK : DDERR_INVALIDPARAMS;
  });
}

HRESULT STDMETHODCALLTYPE
D3D7Device::SetClipPlane(DWORD index, d3d7::D3DVALUE *plane) {
  return DDrawLogged("IDirect3DDevice7", 0, "SetClipPlane", this, [&]() -> HRESULT {
    if (!plane)
      return DDERR_INVALIDPARAMS;
    return core()->SetClipPlane(index, plane);
  });
}

HRESULT STDMETHODCALLTYPE
D3D7Device::GetClipPlane(DWORD index, d3d7::D3DVALUE *plane) {
  return DDrawLogged("IDirect3DDevice7", 0, "GetClipPlane", this, [&]() -> HRESULT {
    if (!plane)
      return DDERR_INVALIDPARAMS;
    return core()->GetClipPlane(index, plane);
  });
}

HRESULT STDMETHODCALLTYPE
D3D7Device::GetInfo(DWORD info_id, void *info, DWORD info_size) {
  return DDrawLogged("IDirect3DDevice7", 0, "GetInfo", this, [&]() -> HRESULT {
    // no statistics; Windows answers S_FALSE too
    return S_FALSE;
  });
}

/* ---- vertex buffer ---- */

D3D7VertexBuffer::D3D7VertexBuffer(DDrawInterface *ddraw, const d3d7::D3DVERTEXBUFFERDESC &desc, UINT stride)
    : ddraw_(ddraw), desc_(desc), stride_(stride), data_(size_t(stride) * desc.dwNumVertices) {
  static_cast<IDirectDraw7 *>(ddraw_)->AddRef();
}

D3D7VertexBuffer::~D3D7VertexBuffer() {
  static_cast<IDirectDraw7 *>(ddraw_)->Release();
}

HRESULT STDMETHODCALLTYPE
D3D7VertexBuffer::QueryInterface(REFIID riid, void **ppvObject) {
  return DDrawLogged("IDirect3DVertexBuffer7", 0, "QueryInterface", this, [&]() -> HRESULT {
    if (!ppvObject)
      return E_POINTER;
    *ppvObject = nullptr;
    if (riid != __uuidof(IUnknown) && riid != __uuidof(d3d7::IDirect3DVertexBuffer7))
      return E_NOINTERFACE;
    AddRef();
    *ppvObject = static_cast<d3d7::IDirect3DVertexBuffer7 *>(this);
    return S_OK;
  });
}

HRESULT STDMETHODCALLTYPE
D3D7VertexBuffer::Lock(DWORD flags, void **data, DWORD *data_size) {
  return DDrawLogged("IDirect3DVertexBuffer7", 0, "Lock", this, [&]() -> HRESULT {
    if (!data)
      return DDERR_INVALIDPARAMS;
    *data = data_.data();
    if (data_size)
      *data_size = DWORD(data_.size());
    return D3D_OK;
  });
}

HRESULT STDMETHODCALLTYPE
D3D7VertexBuffer::Unlock() {
  return DDrawLogged("IDirect3DVertexBuffer7", 0, "Unlock", this, [&]() -> HRESULT {
    return D3D_OK;
  });
}

HRESULT STDMETHODCALLTYPE
D3D7VertexBuffer::ProcessVertices(
    DWORD vertex_op, DWORD dst_idx, DWORD count, d3d7::IDirect3DVertexBuffer7 *src_buffer, DWORD src_idx,
    d3d7::IDirect3DDevice7 *device, DWORD flags
) {
  return DDrawLogged("IDirect3DVertexBuffer7", 0, "ProcessVertices", this, [&]() -> HRESULT {
    ERR("ddraw: ProcessVertices isn't handled");
    return DDERR_UNSUPPORTED;
  });
}

HRESULT STDMETHODCALLTYPE
D3D7VertexBuffer::GetVertexBufferDesc(d3d7::D3DVERTEXBUFFERDESC *desc) {
  return DDrawLogged("IDirect3DVertexBuffer7", 0, "GetVertexBufferDesc", this, [&]() -> HRESULT {
    if (!desc)
      return DDERR_INVALIDPARAMS;
    DWORD size = desc->dwSize;
    *desc = desc_;
    desc->dwSize = size;
    return D3D_OK;
  });
}

HRESULT STDMETHODCALLTYPE
D3D7VertexBuffer::Optimize(d3d7::IDirect3DDevice7 *device, DWORD flags) {
  return DDrawLogged("IDirect3DVertexBuffer7", 0, "Optimize", this, [&]() -> HRESULT {
    return D3D_OK;
  });
}

HRESULT STDMETHODCALLTYPE
D3D7VertexBuffer::ProcessVerticesStrided(
    DWORD vertex_op, DWORD dst_idx, DWORD count, d3d7::D3DDRAWPRIMITIVESTRIDEDDATA *data, DWORD fvf,
    d3d7::IDirect3DDevice7 *device, DWORD flags
) {
  return DDrawLogged("IDirect3DVertexBuffer7", 0, "ProcessVerticesStrided", this, [&]() -> HRESULT {
    ERR("ddraw: ProcessVerticesStrided isn't handled");
    return DDERR_UNSUPPORTED;
  });
}

} // namespace dxvk
