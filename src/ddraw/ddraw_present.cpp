/*
 * The DirectDraw object's core device and the primary surface on screen.
 */

#include "ddraw_clipper.h"
#include "ddraw_log.h"
#include "ddraw_interface.h"
#include "ddraw_palette.h"
#include "ddraw_surface.h"
#include "../util/log/log.h"
#include <algorithm>

namespace dxvk {

namespace {

constexpr wchar_t kDeviceWindowClass[] = L"dxvk_ddraw_device";

HWND
CreateDeviceWindow() {
  WNDCLASSW wc = {};
  wc.lpfnWndProc = DefWindowProcW;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.lpszClassName = kDeviceWindowClass;
  // a second registration fails harmlessly: the class is already there
  RegisterClassW(&wc);
  return CreateWindowExW(
      WS_EX_TOOLWINDOW, kDeviceWindowClass, L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, wc.hInstance, nullptr
  );
}

} // namespace

IDirect3DDevice9 *
DDrawInterface::device() {
  if (device_)
    return device_.ptr();
  if (!device_window_)
    device_window_ = CreateDeviceWindow();
  if (!device_window_) {
    ERR("ddraw: can't create the device window");
    return nullptr;
  }
  D3DPRESENT_PARAMETERS pp = {};
  pp.Windowed = TRUE;
  pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
  pp.BackBufferWidth = 1;
  pp.BackBufferHeight = 1;
  pp.BackBufferFormat = D3DFMT_X8R8G8B8;
  pp.hDeviceWindow = device_window_;
  IDirect3DDevice9 *device = nullptr;
  // DirectDraw objects may be used from any thread, as PopCap's loader thread does
  HRESULT hr = d3d9_->CreateDevice(
      0, D3DDEVTYPE_HAL, device_window_,
      D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE | D3DCREATE_MULTITHREADED, &pp, &device
  );
  if (FAILED(hr)) {
    ERR("ddraw: can't create the d3d9 device: ", DDrawHResult(hr));
    return nullptr;
  }
  device_ = device;
  device->Release();
  return device_.ptr();
}

HRESULT
DDrawInterface::fillDepth(IDirect3DSurface9 *depth, const RECT &rect, float z) {
  IDirect3DDevice9 *device = this->device();
  D3DSURFACE_DESC desc;
  depth->GetDesc(&desc);
  D3DSURFACE_DESC target_desc = {};
  if (depth_fill_target_)
    depth_fill_target_->GetDesc(&target_desc);
  if (!depth_fill_target_ || target_desc.Width < desc.Width || target_desc.Height < desc.Height) {
    depth_fill_target_ = nullptr;
    IDirect3DSurface9 *target = nullptr;
    HRESULT hr = device->CreateRenderTarget(
        desc.Width, desc.Height, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &target, nullptr
    );
    if (FAILED(hr))
      return hr;
    depth_fill_target_ = target;
    target->Release();
  }
  // the device's own targets and viewport come back after
  Com<IDirect3DSurface9> color, old_depth;
  device->GetRenderTarget(0, &color);
  device->GetDepthStencilSurface(&old_depth);
  D3DVIEWPORT9 viewport;
  device->GetViewport(&viewport);
  device->SetRenderTarget(0, depth_fill_target_.ptr());
  device->SetDepthStencilSurface(depth);
  D3DVIEWPORT9 whole = {0, 0, desc.Width, desc.Height, 0.0f, 1.0f};
  device->SetViewport(&whole);
  ::D3DRECT area = {rect.left, rect.top, rect.right, rect.bottom};
  HRESULT hr = device->Clear(1, &area, D3DCLEAR_ZBUFFER, 0, z, 0);
  device->SetRenderTarget(0, color.ptr());
  device->SetDepthStencilSurface(old_depth.ptr());
  device->SetViewport(&viewport);
  return hr;
}

void
DDrawInterface::surfaceCreated(DDrawSurface *surface) {
  surfaces_.push_back(surface);
  if (surface->isPrimary())
    primary_ = surface;
}

void
DDrawInterface::surfaceDestroyed(DDrawSurface *surface) {
  surfaces_.erase(std::remove(surfaces_.begin(), surfaces_.end(), surface), surfaces_.end());
  if (primary_ == surface) {
    primary_ = nullptr;
    present_chain_ = nullptr;
    present_window_ = nullptr;
    p8_cpu_ = nullptr;
    p8_gpu_ = nullptr;
  }
}

HWND
DDrawInterface::presentWindow() const {
  if (!fullscreen() && primary_ && primary_->clipper() && primary_->clipper()->window())
    return primary_->clipper()->window();
  return window_;
}

void
DDrawInterface::presentPrimary() {
  auto skipped = [](const char *why) {
    if (DDrawTracing())
      TRACE("ddraw: present skipped: ", why);
  };
  if (!primary_ || !device_)
    return skipped("no primary surface or device");
  HWND window = presentWindow();
  if (!window || !IsWindow(window))
    return skipped("no window");

  RECT source;
  UINT width, height;
  if (fullscreen()) {
    width = mode_.width;
    height = mode_.height;
    source = {0, 0, LONG(width), LONG(height)};
  } else {
    // windowed, the primary is the screen: show the part of it under the window's client area
    RECT client;
    GetClientRect(window, &client);
    POINT origin = {0, 0};
    ClientToScreen(window, &origin);
    width = UINT(client.right);
    height = UINT(client.bottom);
    RECT on_screen = {origin.x, origin.y, origin.x + client.right, origin.y + client.bottom};
    RECT bounds = {0, 0, LONG(primary_->desc().dwWidth), LONG(primary_->desc().dwHeight)};
    if (!IntersectRect(&source, &on_screen, &bounds))
      return skipped("the window is off the primary");
  }
  if (!width || !height)
    return skipped("the window has no client area");

  if (!present_chain_ || present_window_ != window || present_width_ != width || present_height_ != height) {
    present_chain_ = nullptr;
    D3DPRESENT_PARAMETERS pp = {};
    pp.Windowed = TRUE;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.BackBufferWidth = width;
    pp.BackBufferHeight = height;
    pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.BackBufferCount = 1;
    pp.hDeviceWindow = window;
    pp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
    IDirect3DSwapChain9 *chain = nullptr;
    HRESULT hr = device_->CreateAdditionalSwapChain(&pp, &chain);
    if (FAILED(hr)) {
      ERR("ddraw: can't present into window ", window, ": ", DDrawHResult(hr));
      return;
    }
    present_chain_ = chain;
    chain->Release();
    present_window_ = window;
    present_width_ = width;
    present_height_ = height;
  }

  IDirect3DSurface9 *shown = primary_->core();
  if (primary_->format() == D3DFMT_P8) {
    if (!convertP8())
      return;
    shown = p8_gpu_.ptr();
  }
  Com<IDirect3DSurface9> back;
  if (FAILED(present_chain_->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &back)))
    return;
  device_->StretchRect(shown, &source, back.ptr(), nullptr, D3DTEXF_POINT);
  present_chain_->Present(nullptr, nullptr, nullptr, nullptr, 0);
  if (DDrawTracing())
    TRACE("ddraw: presented ", source.left, ",", source.top, "-", source.right, ",", source.bottom, " to ", window);
}

bool
DDrawInterface::convertP8() {
  UINT w = primary_->desc().dwWidth, h = primary_->desc().dwHeight;
  if (!p8_cpu_) {
    IDirect3DSurface9 *cpu = nullptr, *gpu = nullptr;
    if (FAILED(device_->CreateOffscreenPlainSurface(w, h, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &cpu, nullptr)))
      return false;
    p8_cpu_ = cpu;
    cpu->Release();
    if (FAILED(device_->CreateRenderTarget(w, h, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &gpu, nullptr)))
      return false;
    p8_gpu_ = gpu;
    gpu->Release();
  }
  PALETTEENTRY gray[256];
  for (int i = 0; i < 256; i++)
    gray[i] = {BYTE(i), BYTE(i), BYTE(i), 0};
  const PALETTEENTRY *colors = primary_->palette() ? primary_->palette()->colors() : gray;
  D3DLOCKED_RECT indices, rows;
  if (FAILED(primary_->core()->LockRect(&indices, nullptr, D3DLOCK_READONLY)))
    return false;
  if (FAILED(p8_cpu_->LockRect(&rows, nullptr, D3DLOCK_DISCARD))) {
    primary_->core()->UnlockRect();
    return false;
  }
  // the indices turn into colours through the primary's palette
  for (UINT y = 0; y < h; y++) {
    const auto *in = static_cast<const uint8_t *>(indices.pBits) + size_t(y) * indices.Pitch;
    auto *out = reinterpret_cast<uint32_t *>(static_cast<uint8_t *>(rows.pBits) + size_t(y) * rows.Pitch);
    for (UINT x = 0; x < w; x++) {
      const PALETTEENTRY &c = colors[in[x]];
      out[x] = 0xff000000u | (uint32_t(c.peRed) << 16) | (uint32_t(c.peGreen) << 8) | c.peBlue;
    }
  }
  p8_cpu_->UnlockRect();
  primary_->core()->UnlockRect();
  return SUCCEEDED(device_->UpdateSurface(p8_cpu_.ptr(), nullptr, p8_gpu_.ptr(), nullptr));
}

} // namespace dxvk
