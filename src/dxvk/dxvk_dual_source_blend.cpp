#include <optional>

#include "dxvk_dual_source_blend.h"

namespace dxvk {

  using dxbc_spv::ir::IoBlendFactor;
  using dxbc_spv::ir::IoDualSourceAlpha;

  static std::optional<IoBlendFactor> getShaderBlendFactor(VkBlendFactor factor) {
    switch (factor) {
      case VK_BLEND_FACTOR_ZERO:                      return IoBlendFactor::eZero;
      case VK_BLEND_FACTOR_ONE:                       return IoBlendFactor::eOne;
      case VK_BLEND_FACTOR_SRC_COLOR:                 return IoBlendFactor::eSrc0Color;
      case VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR:       return IoBlendFactor::eInvSrc0Color;
      case VK_BLEND_FACTOR_SRC_ALPHA:                 return IoBlendFactor::eSrc0Alpha;
      case VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA:       return IoBlendFactor::eInvSrc0Alpha;
      case VK_BLEND_FACTOR_SRC1_COLOR:                return IoBlendFactor::eSrc1Color;
      case VK_BLEND_FACTOR_ONE_MINUS_SRC1_COLOR:      return IoBlendFactor::eInvSrc1Color;
      case VK_BLEND_FACTOR_SRC1_ALPHA:                return IoBlendFactor::eSrc1Alpha;
      case VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA:      return IoBlendFactor::eInvSrc1Alpha;
      default:                                        return std::nullopt;
    }
  }


  static bool readsSource(VkBlendFactor factor) {
    auto shaderFactor = getShaderBlendFactor(factor);

    return factor == VK_BLEND_FACTOR_SRC_ALPHA_SATURATE
      || (shaderFactor && *shaderFactor != IoBlendFactor::eZero && *shaderFactor != IoBlendFactor::eOne);
  }


  static bool isScalarFactor(IoBlendFactor factor) {
    return factor != IoBlendFactor::eSrc0Color && factor != IoBlendFactor::eInvSrc0Color
        && factor != IoBlendFactor::eSrc1Color && factor != IoBlendFactor::eInvSrc1Color;
  }


  // Value a factor has in the alpha slot, where color factors read alpha
  static IoBlendFactor getAlphaSlotFactor(IoBlendFactor factor) {
    switch (factor) {
      case IoBlendFactor::eSrc0Color:     return IoBlendFactor::eSrc0Alpha;
      case IoBlendFactor::eInvSrc0Color:  return IoBlendFactor::eInvSrc0Alpha;
      case IoBlendFactor::eSrc1Color:     return IoBlendFactor::eSrc1Alpha;
      case IoBlendFactor::eInvSrc1Color:  return IoBlendFactor::eInvSrc1Alpha;
      default:                            return factor;
    }
  }


  static bool ignoresFactors(VkBlendOp op) {
    return op == VK_BLEND_OP_MIN || op == VK_BLEND_OP_MAX;
  }


  DxvkDualSourceBlendLowering lowerDualSourceBlend(
    const VkPipelineColorBlendAttachmentState& blend) {
    DxvkDualSourceBlendLowering result;
    result.blend = blend;

    // Min and max ignore factors, which still must not be dual-source
    if (ignoresFactors(blend.colorBlendOp)) {
      result.blend.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
      result.blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
    }

    if (ignoresFactors(blend.alphaBlendOp)) {
      result.blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
      result.blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    }

    // Color: output 0 color carries the source term, or the destination
    // factor if there is no source term. A destination factor that reads
    // the shader otherwise moves to output 0 alpha.
    std::optional<IoBlendFactor> alphaCarrier;

    if (!ignoresFactors(blend.colorBlendOp)) {
      auto srcFactor = getShaderBlendFactor(blend.srcColorBlendFactor);
      auto dstFactor = getShaderBlendFactor(blend.dstColorBlendFactor);

      if (dstFactor && readsSource(blend.dstColorBlendFactor) && blend.srcColorBlendFactor == VK_BLEND_FACTOR_ZERO) {
        result.shader.colorFactor = *dstFactor;
        result.shader.colorIsFactor = true;
        result.blend.dstColorBlendFactor = VK_BLEND_FACTOR_SRC_COLOR;
      } else {
        if (dstFactor && readsSource(blend.dstColorBlendFactor)) {
          alphaCarrier = *dstFactor;
          result.exact &= isScalarFactor(*dstFactor);
          result.blend.dstColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        }

        if (srcFactor) {
          result.shader.colorFactor = *srcFactor;
          result.blend.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
        } else {
          result.exact &= !readsSource(blend.srcColorBlendFactor) || !alphaCarrier;
        }
      }
    }

    // Alpha: output 0 alpha carries the color destination factor if there
    // is one, otherwise the alpha source term or destination factor.
    auto srcAlphaFactor = getShaderBlendFactor(blend.srcAlphaBlendFactor);
    auto dstAlphaFactor = getShaderBlendFactor(blend.dstAlphaBlendFactor);

    bool alphaWritten = blend.colorWriteMask & VK_COLOR_COMPONENT_A_BIT;

    if (!alphaWritten) {
      result.blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
      result.blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    }

    if (alphaCarrier) {
      result.shader.alphaFactor = *alphaCarrier;
      result.shader.alphaMode = isScalarFactor(*alphaCarrier)
        ? IoDualSourceAlpha::eFactor
        : IoDualSourceAlpha::eFactorAverage;

      if (!alphaWritten) {
        // Alpha factors were cleared above
      } else if (ignoresFactors(blend.alphaBlendOp)) {
        result.exact = false;
      } else {
        if (readsSource(blend.dstAlphaBlendFactor)) {
          result.exact &= dstAlphaFactor && result.shader.alphaMode == IoDualSourceAlpha::eFactor
            && getAlphaSlotFactor(*dstAlphaFactor) == getAlphaSlotFactor(*alphaCarrier);
          result.blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        }

        result.exact &= blend.srcAlphaBlendFactor == VK_BLEND_FACTOR_ZERO;
        result.blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
      }
    } else if (alphaWritten && !ignoresFactors(blend.alphaBlendOp)) {
      if (dstAlphaFactor && readsSource(blend.dstAlphaBlendFactor) && blend.srcAlphaBlendFactor == VK_BLEND_FACTOR_ZERO) {
        result.shader.alphaFactor = *dstAlphaFactor;
        result.shader.alphaMode = IoDualSourceAlpha::eFactor;
        result.blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
      } else {
        if (srcAlphaFactor) {
          result.shader.alphaFactor = *srcAlphaFactor;
          result.blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        }

        if (dstAlphaFactor && readsSource(blend.dstAlphaBlendFactor)) {
          // Output 0 alpha now holds the scaled source alpha
          auto slotFactor = getAlphaSlotFactor(*dstAlphaFactor);
          bool inverted = slotFactor == IoBlendFactor::eInvSrc0Alpha || slotFactor == IoBlendFactor::eInvSrc1Alpha;

          result.exact &= (slotFactor == IoBlendFactor::eSrc0Alpha || slotFactor == IoBlendFactor::eInvSrc0Alpha)
                       && (!srcAlphaFactor || *srcAlphaFactor == IoBlendFactor::eOne);
          result.blend.dstAlphaBlendFactor = inverted
            ? VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA
            : VK_BLEND_FACTOR_SRC_ALPHA;
        }
      }
    }

    return result;
  }

}
