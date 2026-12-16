#pragma once

#include <array>
#include <unordered_map>

#include "dxvk_shader_builtin.h"

namespace dxvk {

  /**
   * \brief Emits BC block decoding into a built-in shader
   *
   * Used by buffer to image copies into images that hold
   * decoded texels on devices without BC support.
   */
  class DxvkBcDecoder {

  public:

    DxvkBcDecoder(ir::Builder& builder, DxvkBuiltInShader& helper);

    /**
     * \brief Decodes one texel of a block
     *
     * \param [in] format BC format
     * \param [in] block Block as a vector of two or four 32-bit words
     * \param [in] texel Texel coordinate within the block
     * \returns Texel as a four-component float vector
     */
    ir::SsaDef decode(VkFormat format, ir::SsaDef block, ir::SsaDef texel);

  private:

    ir::Builder&        m_builder;
    DxvkBuiltInShader&  m_helper;

    std::unordered_map<const void*, ir::SsaDef> m_tables;

    ir::SsaDef decodeColor(ir::SsaDef lo, ir::SsaDef hi, ir::SsaDef index, bool allowTransparent, ir::SsaDef* alpha);

    ir::SsaDef decodeRed(ir::SsaDef lo, ir::SsaDef hi, ir::SsaDef index, bool isSigned);

    ir::SsaDef decodeExplicitAlpha(ir::SsaDef lo, ir::SsaDef hi, ir::SsaDef index);

    ir::SsaDef decodeBc6(ir::SsaDef block, ir::SsaDef index, bool isSigned);

    ir::SsaDef decodeBc7(ir::SsaDef block, ir::SsaDef index);

    ir::SsaDef extractBits64(ir::SsaDef lo, ir::SsaDef hi, ir::SsaDef offset, uint32_t count);

    ir::SsaDef extractBits(const ir::SsaDef* words, uint32_t wordCount, ir::SsaDef offset, ir::SsaDef count);

    template<size_t N>
    ir::SsaDef lookup(const std::array<uint32_t, N>& table, ir::SsaDef index);

    ir::SsaDef unpackUnorm(ir::SsaDef value, uint32_t offset, uint32_t count);

    ir::SsaDef component(ir::SsaDef vector, uint32_t index);

    ir::SsaDef u32(uint32_t value);

    ir::SsaDef f32(float value);

    ir::SsaDef lerp(ir::SsaDef a, ir::SsaDef b, ir::SsaDef t);

  };

}
