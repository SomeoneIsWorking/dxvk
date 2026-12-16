#pragma once

#include "ddraw_com.h"
#include "ddraw_include.h"
#include "../util/com/com_pointer.h"
#include <unordered_map>
#include <vector>

namespace dxvk {

class DDrawInterface;
class DDrawSurface;

/*
 * A Direct3D 7 device: draws into a DirectDraw surface through the DirectDraw object's d3d9 core
 * device. Its target and the target's z-buffer are bound before each draw, as a Flip moves their
 * pixels to another core surface. States, transforms, lights and draws map onto the core's d3d9
 * equivalents; the states d3d9 dropped are kept here and answered back.
 */
class D3D7Device final : public DDrawComObject<d3d7::IDirect3DDevice7> {
public:
  D3D7Device(DDrawInterface *ddraw, DDrawSurface *target, const GUID &type);
  ~D3D7Device();

  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppvObject) override;

  HRESULT STDMETHODCALLTYPE GetCaps(d3d7::D3DDEVICEDESC7 *desc) override;
  HRESULT STDMETHODCALLTYPE EnumTextureFormats(d3d7::LPD3DENUMPIXELFORMATSCALLBACK cb, void *ctx) override;
  HRESULT STDMETHODCALLTYPE BeginScene() override;
  HRESULT STDMETHODCALLTYPE EndScene() override;
  HRESULT STDMETHODCALLTYPE GetDirect3D(d3d7::IDirect3D7 **d3d) override;
  HRESULT STDMETHODCALLTYPE SetRenderTarget(IDirectDrawSurface7 *surface, DWORD flags) override;
  HRESULT STDMETHODCALLTYPE GetRenderTarget(IDirectDrawSurface7 **surface) override;
  HRESULT STDMETHODCALLTYPE
  Clear(DWORD count, d3d7::D3DRECT *rects, DWORD flags, D3DCOLOR color, d3d7::D3DVALUE z, DWORD stencil) override;
  HRESULT STDMETHODCALLTYPE SetTransform(d3d7::D3DTRANSFORMSTATETYPE state, d3d7::D3DMATRIX *matrix) override;
  HRESULT STDMETHODCALLTYPE GetTransform(d3d7::D3DTRANSFORMSTATETYPE state, d3d7::D3DMATRIX *matrix) override;
  HRESULT STDMETHODCALLTYPE SetViewport(d3d7::D3DVIEWPORT7 *data) override;
  HRESULT STDMETHODCALLTYPE MultiplyTransform(d3d7::D3DTRANSFORMSTATETYPE state, d3d7::D3DMATRIX *matrix) override;
  HRESULT STDMETHODCALLTYPE GetViewport(d3d7::D3DVIEWPORT7 *data) override;
  HRESULT STDMETHODCALLTYPE SetMaterial(d3d7::D3DMATERIAL7 *data) override;
  HRESULT STDMETHODCALLTYPE GetMaterial(d3d7::D3DMATERIAL7 *data) override;
  HRESULT STDMETHODCALLTYPE SetLight(DWORD idx, d3d7::D3DLIGHT7 *data) override;
  HRESULT STDMETHODCALLTYPE GetLight(DWORD idx, d3d7::D3DLIGHT7 *data) override;
  HRESULT STDMETHODCALLTYPE SetRenderState(d3d7::D3DRENDERSTATETYPE state, DWORD value) override;
  HRESULT STDMETHODCALLTYPE GetRenderState(d3d7::D3DRENDERSTATETYPE state, LPDWORD value) override;
  HRESULT STDMETHODCALLTYPE BeginStateBlock() override;
  HRESULT STDMETHODCALLTYPE EndStateBlock(LPDWORD handle) override;
  HRESULT STDMETHODCALLTYPE PreLoad(IDirectDrawSurface7 *surface) override;
  HRESULT STDMETHODCALLTYPE
  DrawPrimitive(d3d7::D3DPRIMITIVETYPE type, DWORD fvf, void *vertices, DWORD vertex_count, DWORD flags) override;
  HRESULT STDMETHODCALLTYPE DrawIndexedPrimitive(
      d3d7::D3DPRIMITIVETYPE type, DWORD fvf, void *vertices, DWORD vertex_count, WORD *indices, DWORD index_count,
      DWORD flags
  ) override;
  HRESULT STDMETHODCALLTYPE SetClipStatus(d3d7::D3DCLIPSTATUS *clip_status) override;
  HRESULT STDMETHODCALLTYPE GetClipStatus(d3d7::D3DCLIPSTATUS *clip_status) override;
  HRESULT STDMETHODCALLTYPE DrawPrimitiveStrided(
      d3d7::D3DPRIMITIVETYPE type, DWORD fvf, d3d7::D3DDRAWPRIMITIVESTRIDEDDATA *data, DWORD vertex_count,
      DWORD flags
  ) override;
  HRESULT STDMETHODCALLTYPE DrawIndexedPrimitiveStrided(
      d3d7::D3DPRIMITIVETYPE type, DWORD fvf, d3d7::D3DDRAWPRIMITIVESTRIDEDDATA *data, DWORD vertex_count,
      WORD *indices, DWORD index_count, DWORD flags
  ) override;
  HRESULT STDMETHODCALLTYPE DrawPrimitiveVB(
      d3d7::D3DPRIMITIVETYPE type, d3d7::IDirect3DVertexBuffer7 *vb, DWORD start_vertex, DWORD vertex_count,
      DWORD flags
  ) override;
  HRESULT STDMETHODCALLTYPE DrawIndexedPrimitiveVB(
      d3d7::D3DPRIMITIVETYPE type, d3d7::IDirect3DVertexBuffer7 *vb, DWORD start_vertex, DWORD vertex_count,
      WORD *indices, DWORD index_count, DWORD flags
  ) override;
  HRESULT STDMETHODCALLTYPE ComputeSphereVisibility(
      ::D3DVECTOR *centers, d3d7::D3DVALUE *radii, DWORD sphere_count, DWORD flags, DWORD *ret
  ) override;
  HRESULT STDMETHODCALLTYPE GetTexture(DWORD stage, IDirectDrawSurface7 **surface) override;
  HRESULT STDMETHODCALLTYPE SetTexture(DWORD stage, IDirectDrawSurface7 *surface) override;
  HRESULT STDMETHODCALLTYPE
  GetTextureStageState(DWORD stage, d3d7::D3DTEXTURESTAGESTATETYPE state, LPDWORD value) override;
  HRESULT STDMETHODCALLTYPE
  SetTextureStageState(DWORD stage, d3d7::D3DTEXTURESTAGESTATETYPE state, DWORD value) override;
  HRESULT STDMETHODCALLTYPE ValidateDevice(LPDWORD passes) override;
  HRESULT STDMETHODCALLTYPE ApplyStateBlock(DWORD handle) override;
  HRESULT STDMETHODCALLTYPE CaptureStateBlock(DWORD handle) override;
  HRESULT STDMETHODCALLTYPE DeleteStateBlock(DWORD handle) override;
  HRESULT STDMETHODCALLTYPE CreateStateBlock(d3d7::D3DSTATEBLOCKTYPE type, LPDWORD handle) override;
  HRESULT STDMETHODCALLTYPE
  Load(IDirectDrawSurface7 *dst_surface, POINT *dst_point, IDirectDrawSurface7 *src_surface, RECT *src_rect,
       DWORD flags) override;
  HRESULT STDMETHODCALLTYPE LightEnable(DWORD index, WINBOOL enable) override;
  HRESULT STDMETHODCALLTYPE GetLightEnable(DWORD index, WINBOOL *enable) override;
  HRESULT STDMETHODCALLTYPE SetClipPlane(DWORD index, d3d7::D3DVALUE *plane) override;
  HRESULT STDMETHODCALLTYPE GetClipPlane(DWORD index, d3d7::D3DVALUE *plane) override;
  HRESULT STDMETHODCALLTYPE GetInfo(DWORD info_id, void *info, DWORD info_size) override;

private:
  IDirect3DDevice9 *core() const;
  // Binds the target's and its z-buffer's current core surfaces, keeping the viewport.
  void bindTargets();
  // Sets the vertex layout for a Direct3D 7 FVF code; its stride in bytes, or 0 for a bad code.
  UINT useFVF(DWORD fvf);
  HRESULT draw(d3d7::D3DPRIMITIVETYPE type, DWORD fvf, const void *vertices, DWORD vertex_count);
  HRESULT drawIndexed(
      d3d7::D3DPRIMITIVETYPE type, DWORD fvf, const void *vertices, DWORD vertex_count, const WORD *indices,
      DWORD index_count
  );
  // The target shows on screen: present what was drawn into it.
  void drawn();

  DDrawInterface *ddraw_; // holds a reference
  DDrawSurface *target_; // holds a reference
  GUID type_;
  IDirect3DSurface9 *bound_color_ = nullptr;
  IDirect3DSurface9 *bound_depth_ = nullptr;
  DDrawSurface *textures_[8] = {}; // hold references
  // the render states d3d9 dropped, kept for GetRenderState
  DWORD legacy_states_[256] = {};
  std::unordered_map<DWORD, Com<IDirect3DVertexDeclaration9>> declarations_;
  std::vector<Com<IDirect3DStateBlock9>> state_blocks_; // a handle is its index plus one
};

/*
 * A Direct3D 7 vertex buffer: vertices in system memory, drawn the way DrawPrimitive's are.
 */
class D3D7VertexBuffer final : public DDrawComObject<d3d7::IDirect3DVertexBuffer7> {
public:
  D3D7VertexBuffer(DDrawInterface *ddraw, const d3d7::D3DVERTEXBUFFERDESC &desc, UINT stride);
  ~D3D7VertexBuffer();

  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppvObject) override;
  HRESULT STDMETHODCALLTYPE Lock(DWORD flags, void **data, DWORD *data_size) override;
  HRESULT STDMETHODCALLTYPE Unlock() override;
  HRESULT STDMETHODCALLTYPE ProcessVertices(
      DWORD vertex_op, DWORD dst_idx, DWORD count, d3d7::IDirect3DVertexBuffer7 *src_buffer, DWORD src_idx,
      d3d7::IDirect3DDevice7 *device, DWORD flags
  ) override;
  HRESULT STDMETHODCALLTYPE GetVertexBufferDesc(d3d7::D3DVERTEXBUFFERDESC *desc) override;
  HRESULT STDMETHODCALLTYPE Optimize(d3d7::IDirect3DDevice7 *device, DWORD flags) override;
  HRESULT STDMETHODCALLTYPE ProcessVerticesStrided(
      DWORD vertex_op, DWORD dst_idx, DWORD count, d3d7::D3DDRAWPRIMITIVESTRIDEDDATA *data, DWORD fvf,
      d3d7::IDirect3DDevice7 *device, DWORD flags
  ) override;

  DWORD
  fvf() const {
    return desc_.dwFVF;
  }
  DWORD
  vertexCount() const {
    return desc_.dwNumVertices;
  }
  const uint8_t *
  vertices(DWORD start) const {
    return data_.data() + size_t(start) * stride_;
  }

private:
  DDrawInterface *ddraw_; // holds a reference
  d3d7::D3DVERTEXBUFFERDESC desc_;
  UINT stride_;
  std::vector<uint8_t> data_;
};


// The device description Direct3D 7 reports for a device of `type`, from the core's d3d9 caps.
void D3D7DeviceDesc(IDirect3D9 *d3d9, const GUID &type, d3d7::D3DDEVICEDESC7 &desc);

} // namespace dxvk
