#pragma once

#include "ddraw_include.h"
#include <d3d9.h>

namespace dxvk {

// The D3D9 format of a DirectDraw pixel format, or D3DFMT_UNKNOWN when the core has none.
D3DFORMAT DDrawFormatToD3D9(const DDPIXELFORMAT &format);

// The DirectDraw pixel format of a D3D9 format; false when it has none.
bool DDrawFormatFromD3D9(D3DFORMAT format, DDPIXELFORMAT &out);

// The format a display mode of `bpp` bits presents its primary surface in.
D3DFORMAT DDrawDisplayFormat(DWORD bpp);

} // namespace dxvk
