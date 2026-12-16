#include "ddraw_format.h"
#include <cstring>

namespace dxvk {

namespace {

struct RgbFormat {
  D3DFORMAT format;
  DWORD flags; // DDPF_RGB, DDPF_ALPHAPIXELS, DDPF_LUMINANCE, DDPF_ALPHA, DDPF_PALETTEINDEXED8
  DWORD bits;
  DWORD r, g, b, a;
};

// Masks as DirectDraw reports them; the first match of a mode's bits is its display format.
constexpr RgbFormat kRgbFormats[] = {
    {D3DFMT_X8R8G8B8, DDPF_RGB, 32, 0x00ff0000, 0x0000ff00, 0x000000ff, 0},
    {D3DFMT_A8R8G8B8, DDPF_RGB | DDPF_ALPHAPIXELS, 32, 0x00ff0000, 0x0000ff00, 0x000000ff, 0xff000000},
    {D3DFMT_X8B8G8R8, DDPF_RGB, 32, 0x000000ff, 0x0000ff00, 0x00ff0000, 0},
    {D3DFMT_A8B8G8R8, DDPF_RGB | DDPF_ALPHAPIXELS, 32, 0x000000ff, 0x0000ff00, 0x00ff0000, 0xff000000},
    {D3DFMT_R5G6B5, DDPF_RGB, 16, 0xf800, 0x07e0, 0x001f, 0},
    {D3DFMT_X1R5G5B5, DDPF_RGB, 16, 0x7c00, 0x03e0, 0x001f, 0},
    {D3DFMT_A1R5G5B5, DDPF_RGB | DDPF_ALPHAPIXELS, 16, 0x7c00, 0x03e0, 0x001f, 0x8000},
    {D3DFMT_A4R4G4B4, DDPF_RGB | DDPF_ALPHAPIXELS, 16, 0x0f00, 0x00f0, 0x000f, 0xf000},
    {D3DFMT_X4R4G4B4, DDPF_RGB, 16, 0x0f00, 0x00f0, 0x000f, 0},
    {D3DFMT_P8, DDPF_RGB | DDPF_PALETTEINDEXED8, 8, 0, 0, 0, 0},
    {D3DFMT_L8, DDPF_LUMINANCE, 8, 0xff, 0, 0, 0},
    {D3DFMT_A8L8, DDPF_LUMINANCE | DDPF_ALPHAPIXELS, 16, 0x00ff, 0, 0, 0xff00},
    {D3DFMT_A4L4, DDPF_LUMINANCE | DDPF_ALPHAPIXELS, 8, 0x0f, 0, 0, 0xf0},
    {D3DFMT_A8, DDPF_ALPHA, 8, 0, 0, 0, 0},
};

struct DepthFormat {
  D3DFORMAT format;
  DWORD bits;    // dwZBufferBitDepth: depth and stencil together
  DWORD stencil; // stencil bits
  DWORD z_mask;
  DWORD stencil_mask;
};

constexpr DepthFormat kDepthFormats[] = {
    {D3DFMT_D16, 16, 0, 0x0000ffff, 0},
    {D3DFMT_D24X8, 32, 0, 0xffffff00, 0},
    {D3DFMT_D24S8, 32, 8, 0xffffff00, 0x000000ff},
    {D3DFMT_D32, 32, 0, 0xffffffff, 0},
};

constexpr D3DFORMAT kFourCCFormats[] = {
    D3DFMT_DXT1, D3DFMT_DXT2, D3DFMT_DXT3, D3DFMT_DXT4, D3DFMT_DXT5,
};

} // namespace

D3DFORMAT
DDrawFormatToD3D9(const DDPIXELFORMAT &format) {
  if (format.dwFlags & DDPF_FOURCC) {
    for (D3DFORMAT f : kFourCCFormats) {
      if (format.dwFourCC == DWORD(f))
        return f;
    }
    return D3DFMT_UNKNOWN;
  }
  if (format.dwFlags & DDPF_ZBUFFER) {
    for (const auto &f : kDepthFormats) {
      DWORD stencil = (format.dwFlags & DDPF_STENCILBUFFER) ? format.dwStencilBitDepth : 0;
      if (format.dwZBufferBitDepth == f.bits && stencil == f.stencil &&
          (!format.dwZBitMask || format.dwZBitMask == f.z_mask))
        return f.format;
    }
    // a 24-bit depth buffer without stencil is stored in 32 bits
    if (format.dwZBufferBitDepth == 24)
      return D3DFMT_D24X8;
    return D3DFMT_UNKNOWN;
  }
  const DWORD kinds = DDPF_RGB | DDPF_LUMINANCE | DDPF_ALPHA | DDPF_PALETTEINDEXED8 | DDPF_ALPHAPIXELS;
  for (const auto &f : kRgbFormats) {
    if ((format.dwFlags & kinds) != f.flags || format.dwRGBBitCount != f.bits)
      continue;
    if (f.flags & DDPF_PALETTEINDEXED8)
      return f.format;
    if (f.flags & DDPF_ALPHA)
      return f.format;
    bool alpha = (f.flags & DDPF_ALPHAPIXELS) != 0;
    if (format.dwRBitMask == f.r && format.dwGBitMask == f.g && format.dwBBitMask == f.b &&
        (!alpha || format.dwRGBAlphaBitMask == f.a))
      return f.format;
  }
  return D3DFMT_UNKNOWN;
}

bool
DDrawFormatFromD3D9(D3DFORMAT format, DDPIXELFORMAT &out) {
  std::memset(&out, 0, sizeof(out));
  out.dwSize = sizeof(out);
  for (const auto &f : kRgbFormats) {
    if (f.format != format)
      continue;
    out.dwFlags = f.flags;
    out.dwRGBBitCount = f.bits;
    out.dwRBitMask = f.r;
    out.dwGBitMask = f.g;
    out.dwBBitMask = f.b;
    out.dwRGBAlphaBitMask = f.a;
    if (f.flags & DDPF_ALPHA)
      out.dwAlphaBitDepth = f.bits;
    return true;
  }
  for (const auto &f : kDepthFormats) {
    if (f.format != format)
      continue;
    out.dwFlags = DDPF_ZBUFFER | (f.stencil ? DDPF_STENCILBUFFER : 0);
    out.dwZBufferBitDepth = f.bits;
    out.dwStencilBitDepth = f.stencil;
    out.dwZBitMask = f.z_mask;
    out.dwStencilBitMask = f.stencil_mask;
    return true;
  }
  for (D3DFORMAT f : kFourCCFormats) {
    if (f != format)
      continue;
    out.dwFlags = DDPF_FOURCC;
    out.dwFourCC = DWORD(f);
    return true;
  }
  return false;
}

D3DFORMAT
DDrawDisplayFormat(DWORD bpp) {
  switch (bpp) {
  case 8:
    return D3DFMT_P8;
  case 16:
    return D3DFMT_R5G6B5;
  default:
    return D3DFMT_X8R8G8B8;
  }
}

} // namespace dxvk
