#pragma once

#include <ir/passes/ir_pass_lower_io.h>

#include "dxvk_include.h"

namespace dxvk {

  /**
   * \brief Single-source stand-in for a dual-source blend state
   *
   * On devices without dual-source blending, the fragment shader folds
   * its second output into the first and the blend state reads only the
   * first. Output 0 has four components for five values in general, so
   * a per-component destination factor next to a source term becomes its
   * average, and an alpha source term next to a color destination factor
   * is dropped; \c exact is false then.
   */
  struct DxvkDualSourceBlendLowering {
    dxbc_spv::ir::IoDualSourceBlend     shader = { };
    VkPipelineColorBlendAttachmentState blend = { };
    bool                                exact = true;
  };

  /**
   * \brief Lowers a render target 0 blend state using dual-source factors
   *
   * \param [in] blend Blend state with dual-source factors
   * \returns Shader rewrite and blend state that replace it
   */
  DxvkDualSourceBlendLowering lowerDualSourceBlend(
    const VkPipelineColorBlendAttachmentState& blend);

}
