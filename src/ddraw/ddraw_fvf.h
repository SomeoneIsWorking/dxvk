#pragma once

#include <vector>

#include "ddraw_include.h"

namespace dxvk {

  // A vertex's size in bytes for a flexible vertex format code; 0 for one without a position.
  UINT DDrawFvfStride(DWORD fvf);

  // The vertex elements d3d9 makes of a flexible vertex format code; leaves it as the device's FVF.
  bool DDrawFvfElements(IDirect3DDevice9* device, DWORD fvf, std::vector<D3DVERTEXELEMENT9>& elements);

  // The size in bytes of one vertex element of type `type`.
  UINT DDrawDeclTypeSize(BYTE type);

}
