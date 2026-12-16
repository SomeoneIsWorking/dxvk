#include "ddraw_fvf.h"

namespace dxvk {

  UINT DDrawFvfStride(DWORD fvf) {
    UINT stride = 0;
    switch (fvf & D3DFVF_POSITION_MASK) {
      case D3DFVF_XYZ:    stride = 12; break;
      case D3DFVF_XYZRHW: stride = 16; break;
      case D3DFVF_XYZB1:  stride = 16; break;
      case D3DFVF_XYZB2:  stride = 20; break;
      case D3DFVF_XYZB3:  stride = 24; break;
      case D3DFVF_XYZB4:  stride = 28; break;
      case D3DFVF_XYZB5:  stride = 32; break;
      case D3DFVF_XYZW:   stride = 16; break;
      default:            return 0;
    }
    if (fvf & D3DFVF_NORMAL)
      stride += 12;
    // Direct3D 7's D3DFVF_RESERVED1 has d3d9's D3DFVF_PSIZE bit: a DWORD either way
    if (fvf & D3DFVF_PSIZE)
      stride += 4;
    if (fvf & D3DFVF_DIFFUSE)
      stride += 4;
    if (fvf & D3DFVF_SPECULAR)
      stride += 4;
    UINT coords = (fvf & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT;
    for (UINT i = 0; i < coords; i++) {
      switch ((fvf >> (16 + 2 * i)) & 3) {
        case D3DFVF_TEXTUREFORMAT1: stride += 4;  break;
        case D3DFVF_TEXTUREFORMAT2: stride += 8;  break;
        case D3DFVF_TEXTUREFORMAT3: stride += 12; break;
        case D3DFVF_TEXTUREFORMAT4: stride += 16; break;
      }
    }
    return stride;
  }


  bool DDrawFvfElements(IDirect3DDevice9* device, DWORD fvf, std::vector<D3DVERTEXELEMENT9>& elements) {
    elements.clear();
    if (FAILED(device->SetFVF(fvf)))
      return false;
    IDirect3DVertexDeclaration9* decl = nullptr;
    if (FAILED(device->GetVertexDeclaration(&decl)) || !decl)
      return false;
    UINT count = 0;
    decl->GetDeclaration(nullptr, &count);
    elements.resize(count);
    HRESULT hr = decl->GetDeclaration(elements.data(), &count);
    decl->Release();
    if (FAILED(hr))
      return false;
    // the list ends with D3DDECL_END
    if (!elements.empty())
      elements.pop_back();
    return true;
  }


  UINT DDrawDeclTypeSize(BYTE type) {
    switch (type) {
      case D3DDECLTYPE_FLOAT1:    return 4;
      case D3DDECLTYPE_FLOAT2:    return 8;
      case D3DDECLTYPE_FLOAT3:    return 12;
      case D3DDECLTYPE_FLOAT4:    return 16;
      case D3DDECLTYPE_D3DCOLOR:  return 4;
      case D3DDECLTYPE_UBYTE4:    return 4;
      case D3DDECLTYPE_SHORT2:    return 4;
      case D3DDECLTYPE_SHORT4:    return 8;
      case D3DDECLTYPE_UBYTE4N:   return 4;
      case D3DDECLTYPE_SHORT2N:   return 4;
      case D3DDECLTYPE_SHORT4N:   return 8;
      case D3DDECLTYPE_USHORT2N:  return 4;
      case D3DDECLTYPE_USHORT4N:  return 8;
      case D3DDECLTYPE_UDEC3:     return 4;
      case D3DDECLTYPE_DEC3N:     return 4;
      case D3DDECLTYPE_FLOAT16_2: return 4;
      case D3DDECLTYPE_FLOAT16_4: return 8;
      default:                    return 0;
    }
  }

}
