#pragma once

#include <array>
#include <functional>
#include <vector>

#include "dxvk_meta_bc_decode.h"
#include "dxvk_shader_builtin.h"

namespace dxvk {

  /**
   * \brief Emits ASTC block encoding into a built-in shader
   *
   * Used to upload BC data into ASTC 4x4 images on devices without BC
   * support. A workgroup encodes multiple blocks to fill a subgroup. Each
   * of the invocations for a block decodes some of its texels and tries one
   * way to encode it. All of them pack the one that has the least error.
   */
  class DxvkAstcEncoder {

  public:

    /** Number of texels in a block */
    constexpr static uint32_t TexelCount = 16u;

    /** Number of blocks that a workgroup encodes */
    constexpr static uint32_t BlockCount = 16u;

    /** Number of successive invocations that work on the same block */
    constexpr static uint32_t BlockInvocationCount = 4u;

    /** Number of invocations in a workgroup */
    constexpr static uint32_t InvocationCount = BlockCount * BlockInvocationCount;

    /** Block of transparent black texels, a void extent */
    constexpr static std::array<uint32_t, 4u> ZeroBlock = { 0xfffffdfcu, 0xffffffffu, 0u, 0u };

    DxvkAstcEncoder(ir::Builder& builder, DxvkBuiltInShader& helper);

    /**
     * \brief Encodes the blocks of a workgroup
     *
     * Must be the end of the shader since it moves the cursor into
     * a conditional block.
     * \param [in] invocation Local invocation index
     * \param [in] layout How the BC block of the invocation splits the texels
     * \param [in] decode Emits code to decode the texel with the given
     *    index into a four-component float vector. Values must be
     *    representable as 8-bit unorm.
     * \param [in] store Emits code to store the ASTC block, which is
     *    a vector of four 32-bit words. Called for multiple places in the
     *    shader, of which one invocation of each block executes one.
     */
    void encode(
            ir::SsaDef                              invocation,
      const DxvkBcBlockLayout&                      layout,
      const std::function<ir::SsaDef (ir::SsaDef)>& decode,
      const std::function<void (ir::SsaDef)>&       store);

  private:

    using Color = std::array<ir::SsaDef, 4u>;
    using Values = std::vector<ir::SsaDef>;

    /** Quantization of endpoints or weights */
    struct Quantization {
      ir::SsaDef maxIndex;
      ir::SsaDef tableOffset;
      ir::SsaDef bitCount;
      ir::SsaDef hasTrits;
    };

    /** One way to encode a block */
    struct Mode {
      ir::SsaDef    info;
      Quantization  endpoints;
      Quantization  weights;
      ir::SsaDef    twoSubsets;
      ir::SsaDef    twoPlanes;
      ir::SsaDef    hasAlpha;
      /** Set if the first endpoint is a scaled copy of the second */
      ir::SsaDef    scaled;
      /** Texels of the second subset, and the partition seed above */
      ir::SsaDef    partition;
      /** Channel of the second plane */
      ir::SsaDef    plane;
    };

    /** Set of texels and channels that one pair of endpoints covers */
    struct LineInfo {
      ir::SsaDef  members;
      Color       channels;
    };

    /** Values that describe a pair of endpoints with its weights */
    enum LineValue : uint32_t {
      /** Two words with one level index per channel */
      LineEndpoints   = 0u,
      LineScale       = 2u,
      /** Two words with one level index per texel */
      LineWeights     = 3u,
      LineDifference  = 5u,
      LineError       = 6u,
      LineValueCount  = 7u,
    };

    ir::Builder&        m_builder;
    DxvkBuiltInShader&  m_helper;

    ir::SsaDef          m_quantizationTable;
    ir::SsaDef          m_levelTable;
    ir::SsaDef          m_modeTable;
    ir::SsaDef          m_partitionTable;
    ir::SsaDef          m_tritTable;

    ir::SsaDef          m_texels = { };
    ir::SsaDef          m_firstTexel = { };

    Mode loadMode(ir::SsaDef index, const DxvkBcBlockLayout& layout);

    Values fitLine(const Mode& mode, const LineInfo& info);

    Values quantizeLine(const Mode& mode, const LineInfo& info,
      ir::SsaDef count, const Color& sum, std::array<Color, 2u>& ends);

    Values packBlock(const Mode& mode, const ir::SsaDef* first,
      const ir::SsaDef* second, ir::SsaDef part);

    Values packSequence(const Quantization& quantization, ir::SsaDef count,
      ir::SsaDef base, ir::SsaDef part,
      const std::function<ir::SsaDef (ir::SsaDef)>& getIndex);

    void insertBits(Values& words, ir::SsaDef value, ir::SsaDef offset);

    Values loop(ir::SsaDef count, const Values& values,
      const std::function<void (ir::SsaDef, Values&)>& body);

    ir::SsaDef loadTexel(ir::SsaDef index);

    Color loadColor(const LineInfo& info, ir::SsaDef index);

    ir::SsaDef getBit(ir::SsaDef mask, ir::SsaDef index);

    ir::SsaDef getMember(const LineInfo& info, ir::SsaDef index);

    Color normalize(const Color& value);

    Quantization loadQuantization(ir::SsaDef index);

    ir::SsaDef loadLevel(const Quantization& quantization, ir::SsaDef index);

    template<size_t N>
    ir::SsaDef declareTable(const std::array<uint32_t, N>& table);

    ir::SsaDef lookup(ir::SsaDef table, ir::SsaDef index);

    ir::SsaDef dot(const Color& a, const Color& b);

    ir::SsaDef u32(uint32_t value);
    ir::SsaDef f32(float value);

    ir::SsaDef fadd(ir::SsaDef a, ir::SsaDef b);
    ir::SsaDef fsub(ir::SsaDef a, ir::SsaDef b);
    ir::SsaDef fmul(ir::SsaDef a, ir::SsaDef b);
    ir::SsaDef fmad(ir::SsaDef a, ir::SsaDef b, ir::SsaDef c);
    ir::SsaDef fdivOrZero(ir::SsaDef a, ir::SsaDef b, float minimum);
    ir::SsaDef saturate(ir::SsaDef a);
    ir::SsaDef roundToU32(ir::SsaDef a);
    ir::SsaDef toF32(ir::SsaDef a);

    ir::SsaDef iadd(ir::SsaDef a, ir::SsaDef b);
    ir::SsaDef isub(ir::SsaDef a, ir::SsaDef b);
    ir::SsaDef imul(ir::SsaDef a, ir::SsaDef b);
    ir::SsaDef iand(ir::SsaDef a, ir::SsaDef b);
    ir::SsaDef ior(ir::SsaDef a, ir::SsaDef b);
    ir::SsaDef ixor(ir::SsaDef a, ir::SsaDef b);
    ir::SsaDef shl(ir::SsaDef a, ir::SsaDef b);
    ir::SsaDef shr(ir::SsaDef a, ir::SsaDef b);
    ir::SsaDef bits(ir::SsaDef a, uint32_t offset, uint32_t count);

    ir::SsaDef ieq(ir::SsaDef a, ir::SsaDef b);
    ir::SsaDef flt(ir::SsaDef a, ir::SsaDef b);
    ir::SsaDef both(ir::SsaDef a, ir::SsaDef b);
    ir::SsaDef negate(ir::SsaDef a);

    ir::SsaDef pick(ir::SsaDef cond, ir::SsaDef a, ir::SsaDef b);

  };

}
