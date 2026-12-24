#include <algorithm>
#include <vector>

#include "dxvk_meta_astc_encode.h"

namespace dxvk {

  /** Level count of a quantization is a power of two, or three times one */
  struct AstcQuantization {
    uint32_t bits;
    bool     trits;

    constexpr uint32_t levelCount() const {
      return (trits ? 3u : 1u) << bits;
    }

    constexpr uint32_t sequenceBits(uint32_t valueCount) const {
      return valueCount * bits + (trits ? (8u * valueCount + 4u) / 5u : 0u);
    }
  };

  enum AstcEndpointQuant : uint32_t {
    E16, E24, E48, E64, E192, EndpointQuantCount
  };

  enum AstcWeightQuant : uint32_t {
    W3, W4, W6, W8, W16, WeightQuantCount
  };

  constexpr std::array<AstcQuantization, EndpointQuantCount + WeightQuantCount> AstcQuantizations = {{
    { 4u, false }, { 3u, true  }, { 4u, true  }, { 6u, false }, { 6u, true  },
    { 0u, true  }, { 2u, false }, { 1u, true  }, { 3u, false }, { 4u, false },
  }};

  constexpr uint32_t getAstcLevelCount() {
    uint32_t count = 0u;

    for (const auto& q : AstcQuantizations)
      count += q.levelCount();

    return count;
  }

  // Bits 0-8: level count minus one, 9-19: first level, 20-23: bits, 24: trits
  constexpr std::array<uint32_t, AstcQuantizations.size()> getAstcQuantizationTable() {
    std::array<uint32_t, AstcQuantizations.size()> result = { };
    uint32_t offset = 0u;

    for (size_t i = 0u; i < result.size(); i++) {
      const auto& q = AstcQuantizations[i];
      result[i] = (q.levelCount() - 1u) | (offset << 9u) | (q.bits << 20u) | (uint32_t(q.trits) << 24u);
      offset += q.levelCount();
    }

    return result;
  }

  constexpr uint32_t replicateBits(uint32_t value, uint32_t bits, uint32_t count) {
    uint32_t result = 0u;

    for (int32_t shift = int32_t(count - bits); shift > -int32_t(bits); shift -= int32_t(bits))
      result |= shift >= 0 ? value << shift : value >> -shift;

    return result;
  }

  // Color value from 0 to 255 of an endpoint code
  constexpr uint32_t unquantizeAstcEndpoint(const AstcQuantization& q, uint32_t code) {
    if (!q.trits)
      return replicateBits(code, q.bits, 8u);

    uint32_t trit = code >> q.bits;
    uint32_t a = code & 1u ? 0x1ffu : 0u;
    uint32_t b = (code & ((1u << q.bits) - 1u)) >> 1u;
    uint32_t c = 0u;

    // The bits after the lowest repeat from the top of nine
    switch (q.bits) {
      case 3u: b = (b << 7u) | (b << 2u) | b; c = 44u; break;
      case 4u: b = (b << 6u) | b; c = 22u; break;
      case 6u: b = (b << 4u) | (b >> 4u); c = 5u; break;
    }

    uint32_t t = (trit * c + b) ^ a;
    return (a & 0x80u) | (t >> 2u);
  }

  // Interpolation weight from 0 to 64 of a weight code
  constexpr uint32_t unquantizeAstcWeight(const AstcQuantization& q, uint32_t code) {
    uint32_t t = 0u;

    if (!q.trits) {
      t = replicateBits(code, q.bits, 6u);
    } else if (!q.bits) {
      t = code == 2u ? 63u : code * 32u;
    } else {
      uint32_t trit = code >> q.bits;
      uint32_t a = code & 1u ? 0x7fu : 0u;
      uint32_t b = (code & ((1u << q.bits) - 1u)) >> 1u;
      uint32_t c = 50u;

      t = (trit * c + b) ^ a;
      t = (a & 0x20u) | (t >> 2u);
    }

    return t > 32u ? t + 1u : t;
  }

  // Two levels per word, each its value in the low byte and its code in the high byte
  using AstcLevelTable = std::array<uint32_t, (getAstcLevelCount() + 1u) / 2u>;

  static AstcLevelTable getAstcLevelTable() {
    AstcLevelTable result = { };
    uint32_t offset = 0u;

    for (size_t i = 0u; i < AstcQuantizations.size(); i++) {
      const auto& q = AstcQuantizations[i];
      std::vector<uint32_t> levels;

      for (uint32_t code = 0u; code < q.levelCount(); code++) {
        uint32_t value = i < EndpointQuantCount
          ? unquantizeAstcEndpoint(q, code)
          : unquantizeAstcWeight(q, code);
        levels.push_back(value | (code << 8u));
      }

      std::sort(levels.begin(), levels.end(), [] (uint32_t a, uint32_t b) {
        return (a & 0xffu) < (b & 0xffu);
      });

      for (uint32_t level : levels) {
        result[offset >> 1u] |= level << (16u * (offset & 1u));
        offset++;
      }
    }

    return result;
  }

  static uint32_t decodeAstcTrits(uint32_t t) {
    // Returns the five trits as a base three number
    std::array<uint32_t, 5u> trits = { };
    uint32_t c = 0u;

    if (((t >> 2u) & 7u) == 7u) {
      c = ((t >> 5u) << 2u) | (t & 3u);
      trits[4u] = 2u;
      trits[3u] = 2u;
    } else {
      c = t & 0x1fu;

      if (((t >> 5u) & 3u) == 3u) {
        trits[4u] = 2u;
        trits[3u] = t >> 7u;
      } else {
        trits[4u] = t >> 7u;
        trits[3u] = (t >> 5u) & 3u;
      }
    }

    if ((c & 3u) == 3u) {
      trits[2u] = 2u;
      trits[1u] = c >> 4u;
      trits[0u] = ((c >> 2u) & 2u) | (((c >> 2u) & 1u) & ~(c >> 3u));
    } else if (((c >> 2u) & 3u) == 3u) {
      trits[2u] = 2u;
      trits[1u] = 2u;
      trits[0u] = c & 3u;
    } else {
      trits[2u] = c >> 4u;
      trits[1u] = (c >> 2u) & 3u;
      trits[0u] = (c & 2u) | ((c & 1u) & ~(c >> 1u));
    }

    return trits[0u] + 3u * (trits[1u] + 3u * (trits[2u] + 3u * (trits[3u] + 3u * trits[4u])));
  }

  // Lowest code of five trits, four per word. Sequences that end within
  // a group cut off the high bits, which are zero if the last trits are.
  static std::array<uint32_t, 61u> getAstcTritTable() {
    std::array<uint32_t, 61u> result = { };

    for (uint32_t t = 256u; t--; ) {
      uint32_t index = decodeAstcTrits(t);
      uint32_t shift = 8u * (index & 3u);
      result[index >> 2u] = (result[index >> 2u] & ~(0xffu << shift)) | (t << shift);
    }

    return result;
  }

  // Texels of the second subset of a seed for two partitions in small blocks
  static uint32_t getAstcPartitionMask(uint32_t seed) {
    uint32_t r = seed + 1024u;
    r ^= r >> 15u;  r -= r << 17u;  r += r << 7u;  r += r << 4u;
    r ^= r >> 5u;   r += r << 16u;  r ^= r >> 7u;  r ^= r >> 3u;
    r ^= r << 6u;   r ^= r >> 17u;

    std::array<uint32_t, 4u> s = { };

    for (uint32_t i = 0u; i < s.size(); i++) {
      s[i] = (r >> (4u * i)) & 0xfu;
      s[i] *= s[i];
    }

    uint32_t shift0 = seed & 1u ? (seed & 2u ? 4u : 5u) : 5u;
    uint32_t shift1 = seed & 1u ? 5u : (seed & 2u ? 4u : 5u);

    for (uint32_t i = 0u; i < s.size(); i++)
      s[i] >>= i & 1u ? shift1 : shift0;

    uint32_t mask = 0u;

    for (uint32_t i = 0u; i < 16u; i++) {
      uint32_t x = (i & 3u) << 1u;
      uint32_t y = (i >> 2u) << 1u;
      uint32_t a = (s[0u] * x + s[1u] * y + (r >> 14u)) & 0x3fu;
      uint32_t b = (s[2u] * x + s[3u] * y + (r >> 10u)) & 0x3fu;

      if (a < b)
        mask |= 1u << i;
    }

    return mask;
  }

  // For every BC partition, the ASTC one nearest to it: the texels
  // of its second subset and its seed in the high bits
  static std::array<uint32_t, 64u> getAstcPartitionTable() {
    std::array<uint32_t, 64u> result = { };
    std::array<uint32_t, 64u> distance = { };
    distance.fill(~0u);

    for (uint32_t seed = 0u; seed < 1024u; seed++) {
      uint32_t mask = getAstcPartitionMask(seed);

      if (!mask || mask == 0xffffu)
        continue;

      for (uint32_t i = 0u; i < result.size(); i++) {
        uint32_t d = bit::popcnt(mask ^ DxvkBcDecoder::getPartitionMask(i));
        d = std::min(d, 16u - d);

        if (d < distance[i]) {
          distance[i] = d;
          result[i] = mask | (seed << 16u);
        }
      }
    }

    return result;
  }

  enum class AstcSplit : uint32_t {
    None      = 0u,
    Partition = 1u,
    Plane     = 2u,
  };

  enum class AstcEndpointMode : uint32_t {
    Rgb           = 8u,
    RgbScaleAlpha = 10u,
    Rgba          = 12u,
  };

  // Bits 0-3: endpoint quantization, 4-8: weight quantization, 9-10: split,
  // 11-12: channel of the second plane, 14-17: endpoint mode, 18-28: block mode
  constexpr uint32_t astcMode(AstcSplit split, AstcWeightQuant w, AstcEndpointQuant e, AstcEndpointMode mode, uint32_t plane = 0u) {
    // Range field of the 4x4 weight grid, whose highest bit says high precision
    constexpr std::array<uint32_t, WeightQuantCount> ranges = { 3u, 4u, 6u, 7u, 12u };

    uint32_t range = ranges[w];
    uint32_t block = ((range & 7u) >> 1u) | ((range & 1u) << 4u) | (2u << 5u)
      | ((range >> 3u) << 9u) | (split == AstcSplit::Plane ? 1u << 10u : 0u);

    return e | ((EndpointQuantCount + w) << 4u) | (uint32_t(split) << 9u)
      | (plane << 11u) | (uint32_t(mode) << 14u) | (block << 18u);
  }

  constexpr uint32_t rgb(AstcSplit split, AstcWeightQuant w, AstcEndpointQuant e, uint32_t plane = 0u) {
    return astcMode(split, w, e, AstcEndpointMode::Rgb, plane);
  }

  constexpr uint32_t rgba(AstcSplit split, AstcWeightQuant w, AstcEndpointQuant e, uint32_t plane = 0u) {
    return astcMode(split, w, e, AstcEndpointMode::Rgba, plane);
  }

  // What the invocations try, for blocks that are opaque or have alpha and
  // for each of these, without and with a partition. RGBA endpoints with two
  // planes use the channel that the BC block has separate indices for.
  constexpr std::array<uint32_t, 4u * DxvkAstcEncoder::BlockInvocationCount> AstcModes = {
    rgb(AstcSplit::None, W16, E192),
    rgb(AstcSplit::Plane, W6, E16, 0u),
    rgb(AstcSplit::Plane, W6, E16, 1u),
    rgb(AstcSplit::Plane, W6, E16, 2u),

    rgb(AstcSplit::None, W16, E192),
    rgb(AstcSplit::Partition, W8, E16),
    rgb(AstcSplit::Partition, W6, E24),
    rgb(AstcSplit::Partition, W3, E64),

    rgba(AstcSplit::None, W16, E48),
    rgba(AstcSplit::None, W8, E192),
    rgba(AstcSplit::Plane, W4, E48),
    astcMode(AstcSplit::Plane, W6, E16, AstcEndpointMode::RgbScaleAlpha, 3u),

    rgba(AstcSplit::None, W16, E48),
    rgba(AstcSplit::Partition, W4, E16),
    rgba(AstcSplit::Plane, W4, E48),
    astcMode(AstcSplit::Plane, W6, E16, AstcEndpointMode::RgbScaleAlpha, 3u),
  };

  // Most levels, up to 256, whose sequence fits. The decoder derives
  // the quantization of the endpoints from the space this way.
  constexpr uint32_t getMaxAstcLevelCount(uint32_t valueCount, uint32_t availableBits) {
    uint32_t result = 0u;

    for (uint32_t bits = 0u; bits <= 8u; bits++) {
      if (valueCount * bits <= availableBits)
        result = std::max(result, 1u << bits);

      if (valueCount * bits + (8u * valueCount + 4u) / 5u <= availableBits && bits <= 6u)
        result = std::max(result, 3u << bits);

      if (valueCount * bits + (7u * valueCount + 2u) / 3u <= availableBits && bits <= 5u)
        result = std::max(result, 5u << bits);
    }

    return result;
  }

  constexpr bool checkAstcModes() {
    for (uint32_t mode : AstcModes) {
      uint32_t split = (mode >> 9u) & 3u;
      uint32_t endpointMode = (mode >> 14u) & 0xfu;

      bool twoPlanes = split == uint32_t(AstcSplit::Plane);
      bool twoSubsets = split && !twoPlanes;

      uint32_t weightBits = AstcQuantizations[(mode >> 4u) & 0x1fu].sequenceBits(twoPlanes ? 32u : 16u);

      if (weightBits < 24u || weightBits > 96u)
        return false;

      uint32_t values = endpointMode == uint32_t(AstcEndpointMode::Rgba) ? 8u : 6u;
      uint32_t available = 128u - (twoSubsets ? 29u : 17u) - (twoPlanes ? 2u : 0u) - weightBits;

      if (AstcQuantizations[mode & 0xfu].levelCount() != getMaxAstcLevelCount(twoSubsets ? 2u * values : values, available))
        return false;
    }

    return true;
  }

  static_assert(checkAstcModes());


  DxvkAstcEncoder::DxvkAstcEncoder(ir::Builder& builder, DxvkBuiltInShader& helper)
  : m_builder             (builder),
    m_helper              (helper),
    m_quantizationTable   (declareTable(getAstcQuantizationTable())),
    m_levelTable          (declareTable(getAstcLevelTable())),
    m_modeTable           (declareTable(AstcModes)),
    m_partitionTable      (declareTable(getAstcPartitionTable())),
    m_tritTable           (declareTable(getAstcTritTable())) {

  }


  void DxvkAstcEncoder::encode(
          ir::SsaDef                              invocation,
    const DxvkBcBlockLayout&                      layout,
    const std::function<ir::SsaDef (ir::SsaDef)>& decode,
    const std::function<void (ir::SsaDef)>&       store) {
    ir::SsaDef blockIndex = m_builder.add(ir::Op::UDiv(ir::ScalarType::eU32, invocation, u32(BlockInvocationCount)));
    ir::SsaDef index = isub(invocation, imul(blockIndex, u32(BlockInvocationCount)));

    // Decode a part of the texels and share them with the other
    // invocations that work on the block
    m_texels = m_helper.declareSharedArray(m_builder, ir::ScalarType::eU32, BlockCount * TexelCount, "astc_texels");
    m_firstTexel = imul(blockIndex, u32(TexelCount));

    loop(u32(TexelCount / BlockInvocationCount), { }, [&] (ir::SsaDef i, Values&) {
      ir::SsaDef texelIndex = iadd(index, imul(i, u32(BlockInvocationCount)));
      ir::SsaDef texel = decode(texelIndex);
      ir::SsaDef packed = u32(0u);

      for (uint32_t c = 0u; c < 4u; c++) {
        ir::SsaDef value = m_helper.emitExtractVector(m_builder, texel, c, 1u);
        packed = ior(packed, shl(roundToU32(fmul(value, f32(255.0f))), u32(8u * c)));
      }

      m_builder.add(ir::Op::LdsStore(m_texels, iadd(m_firstTexel, texelIndex), packed));
    });

    m_helper.emitWorkgroupBarrier(m_builder);

    ir::SsaDef firstTexel = loadTexel(u32(0u));

    // Bits that are set in all texels, and those that are not the same in all
    Values common = loop(u32(TexelCount), { u32(~0u), u32(0u) }, [&] (ir::SsaDef i, Values& values) {
      ir::SsaDef texel = loadTexel(i);
      values[0u] = iand(values[0u], texel);
      values[1u] = ior(values[1u], ixor(texel, firstTexel));
    });

    ir::SsaDef opaque = ieq(bits(common[0u], 24u, 8u), u32(0xffu));
    ir::SsaDef changes = common[1u];

    // A block of one color stores that color as 16-bit unorm
    ir::SsaDef solid = ieq(changes, u32(0u));
    ir::SsaDef end = m_helper.emitConditionalBlock(m_builder, both(solid, ieq(index, u32(0u))));

    store(m_builder.add(ir::Op::CompositeConstruct(ir::BasicType(ir::ScalarType::eU32, 4u),
      u32(ZeroBlock[0u]), u32(ZeroBlock[1u]),
      ior(imul(bits(firstTexel, 0u, 8u), u32(0x101u)), imul(bits(firstTexel, 8u, 8u), u32(0x1010000u))),
      ior(imul(bits(firstTexel, 16u, 8u), u32(0x101u)), imul(bits(firstTexel, 24u, 8u), u32(0x1010000u))))));

    m_builder.setCursor(end);

    // Done if this goes for all blocks. The invocations agree on
    // that, so the workgroup can synchronize inside the branch.
    ir::SsaDef flags = m_helper.declareSharedArray(m_builder, ir::ScalarType::eU32, BlockCount, "astc_changes");
    end = m_helper.emitConditionalBlock(m_builder, ieq(index, u32(0u)));
    m_builder.add(ir::Op::LdsStore(flags, blockIndex, changes));
    m_builder.setCursor(end);
    m_helper.emitWorkgroupBarrier(m_builder);

    Values anyChanges = loop(u32(BlockCount), { u32(0u) }, [&] (ir::SsaDef i, Values& values) {
      values[0u] = ior(values[0u], m_builder.add(ir::Op::LdsLoad(ir::ScalarType::eU32, flags, i)));
    });

    m_helper.emitConditionalBlock(m_builder, negate(ieq(anyChanges[0u], u32(0u))));

    // Work out what this invocation tries
    ir::SsaDef modeSet = ior(pick(opaque, u32(0u), u32(2u)), pick(layout.hasPartition, u32(1u), u32(0u)));
    ir::SsaDef firstMode = imul(modeSet, u32(BlockInvocationCount));
    Mode mode = loadMode(iadd(firstMode, index), layout);

    // One line covers the first subset or plane, one the second if there is any
    ir::SsaDef lineCount = pick(m_builder.add(ir::Op::BOr(ir::ScalarType::eBool, mode.twoSubsets, mode.twoPlanes)), u32(2u), u32(1u));

    Values lineValues(2u * LineValueCount, u32(0u));
    lineValues[LineDifference] = f32(0.0f);
    lineValues[LineError] = f32(0.0f);
    lineValues[LineValueCount + LineDifference] = f32(0.0f);
    lineValues[LineValueCount + LineError] = f32(0.0f);

    lineValues = loop(lineCount, lineValues, [&] (ir::SsaDef i, Values& values) {
      ir::SsaDef isSecond = ieq(i, u32(1u));

      LineInfo info = { };
      info.members = pick(mode.twoSubsets, ixor(mode.partition, pick(isSecond, u32(0u), u32(0xffffu))), u32(0xffffu));

      for (uint32_t c = 0u; c < 4u; c++) {
        ir::SsaDef onPlane = pick(ieq(mode.plane, u32(c)), f32(1.0f), f32(0.0f));
        onPlane = pick(isSecond, onPlane, fsub(f32(1.0f), onPlane));
        info.channels[c] = pick(mode.twoPlanes, onPlane, f32(1.0f));
      }

      Values line = fitLine(mode, info);

      for (uint32_t v = 0u; v < LineValueCount; v++) {
        values[v] = pick(isSecond, values[v], line[v]);
        values[LineValueCount + v] = pick(isSecond, line[v], values[LineValueCount + v]);
      }
    });

    // The lowest error wins, the first one if there are more
    ir::SsaDef errors = m_helper.declareSharedArray(m_builder, ir::ScalarType::eF32, InvocationCount, "astc_errors");
    m_builder.add(ir::Op::LdsStore(errors, invocation,
      fadd(lineValues[LineError], lineValues[LineValueCount + LineError])));
    m_helper.emitWorkgroupBarrier(m_builder);

    ir::SsaDef firstError = imul(blockIndex, u32(BlockInvocationCount));
    ir::SsaDef bestError = m_builder.add(ir::Op::LdsLoad(ir::ScalarType::eF32, errors, firstError));
    ir::SsaDef bestIndex = u32(0u);

    for (uint32_t i = 1u; i < BlockInvocationCount; i++) {
      ir::SsaDef error = m_builder.add(ir::Op::LdsLoad(ir::ScalarType::eF32, errors, iadd(firstError, u32(i))));
      ir::SsaDef better = flt(error, bestError);
      bestError = pick(better, error, bestError);
      bestIndex = pick(better, u32(i), bestIndex);
    }

    // Let all invocations write a part of the block since they would only
    // wait for the one with the best result otherwise
    ir::SsaDef lines = m_helper.declareSharedArray(m_builder, ir::ScalarType::eU32, BlockCount * 2u * LineValueCount, "astc_lines");
    ir::SsaDef firstLine = imul(blockIndex, u32(2u * LineValueCount));
    end = m_helper.emitConditionalBlock(m_builder, ieq(index, bestIndex));

    for (uint32_t i = 0u; i < lineValues.size(); i++) {
      m_builder.add(ir::Op::LdsStore(lines, iadd(firstLine, u32(i)),
        m_builder.add(ir::Op::Cast(ir::ScalarType::eU32, lineValues[i]))));
    }

    m_builder.setCursor(end);
    m_helper.emitWorkgroupBarrier(m_builder);

    for (uint32_t i = 0u; i < lineValues.size(); i++) {
      lineValues[i] = m_builder.add(ir::Op::Cast(m_builder.getOp(lineValues[i]).getType().getBaseType(0u),
        m_builder.add(ir::Op::LdsLoad(ir::ScalarType::eU32, lines, iadd(firstLine, u32(i))))));
    }

    Values words = packBlock(loadMode(iadd(firstMode, bestIndex), layout),
      &lineValues[0u], &lineValues[LineValueCount], index);

    ir::SsaDef parts = m_helper.declareSharedArray(m_builder, ir::ScalarType::eU32, InvocationCount * 4u, "astc_parts");

    for (uint32_t i = 0u; i < 4u; i++)
      m_builder.add(ir::Op::LdsStore(parts, iadd(shl(invocation, u32(2u)), u32(i)), words[i]));

    m_helper.emitWorkgroupBarrier(m_builder);
    m_helper.emitConditionalBlock(m_builder, both(negate(solid), ieq(index, u32(0u))));

    for (uint32_t i = 4u; i < 4u * BlockInvocationCount; i++) {
      words[i & 3u] = ior(words[i & 3u], m_builder.add(ir::Op::LdsLoad(ir::ScalarType::eU32,
        parts, iadd(shl(invocation, u32(2u)), u32(i)))));
    }

    store(m_builder.add(ir::Op::CompositeConstruct(ir::BasicType(ir::ScalarType::eU32, 4u),
      words[0u], words[1u], words[2u], words[3u])));
  }


  DxvkAstcEncoder::Mode DxvkAstcEncoder::loadMode(ir::SsaDef index, const DxvkBcBlockLayout& layout) {
    Mode mode = { };
    mode.info = lookup(m_modeTable, index);
    mode.endpoints = loadQuantization(bits(mode.info, 0u, 4u));
    mode.weights = loadQuantization(bits(mode.info, 4u, 5u));
    mode.twoSubsets = ieq(bits(mode.info, 9u, 2u), u32(uint32_t(AstcSplit::Partition)));
    mode.twoPlanes = ieq(bits(mode.info, 9u, 2u), u32(uint32_t(AstcSplit::Plane)));
    mode.hasAlpha = ieq(bits(mode.info, 14u, 4u), u32(uint32_t(AstcEndpointMode::Rgba)));
    mode.scaled = ieq(bits(mode.info, 14u, 4u), u32(uint32_t(AstcEndpointMode::RgbScaleAlpha)));
    mode.partition = lookup(m_partitionTable, layout.partition);
    mode.plane = pick(mode.hasAlpha, layout.plane, bits(mode.info, 11u, 2u));
    return mode;
  }


  DxvkAstcEncoder::Values DxvkAstcEncoder::fitLine(const Mode& mode, const LineInfo& info) {
    // Number of texels, their sum and that of their products
    Values moments = loop(u32(TexelCount), Values(15u, f32(0.0f)), [&] (ir::SsaDef i, Values& values) {
      ir::SsaDef member = getMember(info, i);
      Color texel = loadColor(info, i);

      values[0u] = fadd(values[0u], member);
      uint32_t index = 5u;

      for (uint32_t a = 0u; a < 4u; a++) {
        ir::SsaDef value = fmul(texel[a], member);
        values[1u + a] = fadd(values[1u + a], value);

        for (uint32_t b = a; b < 4u; b++, index++)
          values[index] = fmad(value, texel[b], values[index]);
      }
    });

    ir::SsaDef count = moments[0u];
    Color sum = { moments[1u], moments[2u], moments[3u], moments[4u] };

    // Scaled endpoints share a line with black, so do not center those
    ir::SsaDef scale = pick(mode.scaled, f32(0.0f), fdivOrZero(f32(1.0f), count, 0.5f));
    Color mean = { };

    for (uint32_t c = 0u; c < 4u; c++)
      mean[c] = fmul(sum[c], scale);

    std::array<Color, 4u> covariance = { };

    for (uint32_t a = 0u, index = 5u; a < 4u; a++) {
      for (uint32_t b = a; b < 4u; b++, index++) {
        covariance[a][b] = fsub(moments[index], fmul(sum[a], mean[b]));
        covariance[b][a] = covariance[a][b];
      }
    }

    // Power iteration, starting at the row of the highest variance
    // since that one cannot be perpendicular to the result
    ir::SsaDef variance = covariance[0u][0u];
    Values axis(covariance[0u].begin(), covariance[0u].end());

    for (uint32_t i = 1u; i < 4u; i++) {
      ir::SsaDef higher = flt(variance, covariance[i][i]);
      variance = pick(higher, covariance[i][i], variance);

      for (uint32_t c = 0u; c < 4u; c++)
        axis[c] = pick(higher, covariance[i][c], axis[c]);
    }

    axis = loop(u32(4u), axis, [&] (ir::SsaDef, Values& values) {
      Color direction = normalize({ values[0u], values[1u], values[2u], values[3u] });

      for (uint32_t c = 0u; c < 4u; c++)
        values[c] = dot(covariance[c], direction);
    });

    Color direction = normalize({ axis[0u], axis[1u], axis[2u], axis[3u] });
    ir::SsaDef inverse = fdivOrZero(f32(1.0f), dot(direction, direction), 1.0e-6f);

    // Start with the outermost texels as endpoints
    Values bounds = loop(u32(TexelCount), { f32(1.0e6f), f32(-1.0e6f) }, [&] (ir::SsaDef i, Values& values) {
      Color offset = loadColor(info, i);

      for (uint32_t c = 0u; c < 4u; c++)
        offset[c] = fsub(offset[c], mean[c]);

      ir::SsaDef position = fmul(dot(offset, direction), inverse);
      ir::SsaDef isMember = flt(f32(0.5f), getMember(info, i));

      values[0u] = m_builder.add(ir::Op::FMin(ir::ScalarType::eF32, values[0u], pick(isMember, position, values[0u])));
      values[1u] = m_builder.add(ir::Op::FMax(ir::ScalarType::eF32, values[1u], pick(isMember, position, values[1u])));
    });

    Values values(LineValueCount + 8u, u32(0u));
    values[LineDifference] = f32(0.0f);
    values[LineError] = f32(1.0e12f);

    for (uint32_t c = 0u; c < 4u; c++) {
      values[LineValueCount + c] = fmad(direction[c], bounds[0u], mean[c]);
      values[LineValueCount + 4u + c] = fmad(direction[c], bounds[1u], mean[c]);
    }

    // Solve for the endpoints that suit the chosen weights best and try again
    values = loop(u32(2u), values, [&] (ir::SsaDef, Values& values) {
      std::array<Color, 2u> ends = { };

      for (uint32_t c = 0u; c < 4u; c++) {
        ends[0u][c] = values[LineValueCount + c];
        ends[1u][c] = values[LineValueCount + 4u + c];
      }

      Values line = quantizeLine(mode, info, count, sum, ends);
      ir::SsaDef better = flt(line[LineError], values[LineError]);

      for (uint32_t v = 0u; v < LineValueCount; v++)
        values[v] = pick(better, line[v], values[v]);

      for (uint32_t c = 0u; c < 4u; c++) {
        values[LineValueCount + c] = ends[0u][c];
        values[LineValueCount + 4u + c] = ends[1u][c];
      }
    });

    values.resize(LineValueCount);
    return values;
  }


  DxvkAstcEncoder::Values DxvkAstcEncoder::quantizeLine(const Mode& mode, const LineInfo& info,
      ir::SsaDef count, const Color& sum, std::array<Color, 2u>& ends) {
    Values result(LineValueCount, u32(0u));

    auto quantize = [&] (ir::SsaDef value, ir::SsaDef* index) {
      *index = roundToU32(fmul(saturate(fmul(value, f32(1.0f / 255.0f))), toF32(mode.endpoints.maxIndex)));
      return toF32(bits(loadLevel(mode.endpoints, *index), 0u, 8u));
    };

    std::array<Color, 2u> values = { };

    for (uint32_t e = 0u; e < 2u; e++) {
      for (uint32_t c = 0u; c < 4u; c++) {
        ir::SsaDef index = { };
        values[e][c] = fmul(quantize(ends[e][c], &index), info.channels[c]);
        result[LineEndpoints + e] = ior(result[LineEndpoints + e], shl(index, u32(8u * c)));
      }
    }

    ir::SsaDef ratio = fdivOrZero(dot(ends[0u], values[1u]), dot(values[1u], values[1u]), 0.5f);
    ir::SsaDef scale = quantize(fmul(ratio, f32(256.0f)), &result[LineScale]);

    Color line = { };

    for (uint32_t c = 0u; c < 4u; c++) {
      ir::SsaDef value = m_builder.add(ir::Op::FRound(ir::ScalarType::eF32,
        fmul(fmul(values[1u][c], scale), f32(1.0f / 256.0f)), ir::RoundMode::eNegativeInf));
      values[0u][c] = pick(mode.scaled, value, values[0u][c]);
      line[c] = fsub(values[1u][c], values[0u][c]);
    }

    result[LineDifference] = fadd(fadd(line[0u], line[1u]), line[2u]);

    ir::SsaDef inverse = fdivOrZero(f32(1.0f), dot(line, line), 0.5f);

    // Weights are not evenly spaced, but close enough to compare errors
    ir::SsaDef maxWeight = toF32(mode.weights.maxIndex);
    ir::SsaDef inverseMaxWeight = fdivOrZero(f32(1.0f), maxWeight, 0.5f);

    // Weight indices, error, and sums of the weights, their
    // squares and their products with the texels
    Values fit(9u, f32(0.0f));
    fit[0u] = u32(0u);
    fit[1u] = u32(0u);

    fit = loop(u32(TexelCount), fit, [&] (ir::SsaDef i, Values& fit) {
      ir::SsaDef member = getMember(info, i);
      Color texel = loadColor(info, i);
      Color offset = { };

      for (uint32_t c = 0u; c < 4u; c++)
        offset[c] = fsub(texel[c], values[0u][c]);

      ir::SsaDef index = roundToU32(fmul(saturate(fmul(dot(offset, line), inverse)), maxWeight));
      ir::SsaDef weight = fmul(toF32(index), inverseMaxWeight);

      ir::SsaDef shifted = shl(index, shl(iand(i, u32(7u)), u32(2u)));
      ir::SsaDef inFirst = ieq(shr(i, u32(3u)), u32(0u));
      fit[0u] = ior(fit[0u], pick(inFirst, shifted, u32(0u)));
      fit[1u] = ior(fit[1u], pick(inFirst, u32(0u), shifted));

      for (uint32_t c = 0u; c < 4u; c++)
        offset[c] = fsub(offset[c], fmul(line[c], weight));

      fit[2u] = fmad(dot(offset, offset), member, fit[2u]);

      ir::SsaDef memberWeight = fmul(weight, member);
      fit[3u] = fadd(fit[3u], memberWeight);
      fit[4u] = fmad(memberWeight, weight, fit[4u]);

      for (uint32_t c = 0u; c < 4u; c++)
        fit[5u + c] = fmad(memberWeight, texel[c], fit[5u + c]);
    });

    result[LineWeights] = fit[0u];
    result[LineWeights + 1u] = fit[1u];
    result[LineError] = fit[2u];

    // Least squares, not solvable if all weights are the same
    ir::SsaDef bb = fit[4u];
    ir::SsaDef ab = fsub(fit[3u], bb);
    ir::SsaDef aa = fsub(fsub(count, fit[3u]), ab);

    ir::SsaDef determinant = fsub(fmul(aa, bb), fmul(ab, ab));
    ir::SsaDef solvable = flt(f32(1.0e-3f), determinant);
    ir::SsaDef factor = fdivOrZero(f32(1.0f), determinant, 1.0e-3f);

    for (uint32_t c = 0u; c < 4u; c++) {
      ir::SsaDef sumB = fit[5u + c];
      ir::SsaDef sumA = fsub(sum[c], sumB);

      ir::SsaDef a = fmul(fsub(fmul(sumA, bb), fmul(sumB, ab)), factor);
      ir::SsaDef b = fmul(fsub(fmul(sumB, aa), fmul(sumA, ab)), factor);
      ends[0u][c] = pick(solvable, a, ends[0u][c]);
      ends[1u][c] = pick(solvable, b, ends[1u][c]);
    }

    return result;
  }


  DxvkAstcEncoder::Values DxvkAstcEncoder::packBlock(const Mode& mode, const ir::SsaDef* first,
      const ir::SsaDef* second, ir::SsaDef part) {
    // Two planes belong to one pair of endpoints and share its order, which
    // the decoder takes from the sum of the color channels. Scaled endpoints
    // have none.
    ir::SsaDef sum = fadd(first[LineDifference], second[LineDifference]);

    std::array<ir::SsaDef, 2u> swap = { };
    std::array<Values, 2u> ends = { };

    for (uint32_t l = 0u; l < 2u; l++) {
      const ir::SsaDef* line = l ? second : first;
      swap[l] = flt(pick(mode.twoPlanes, sum, line[LineDifference]), f32(0.0f));
      swap[l] = both(swap[l], negate(mode.scaled));

      ends[l] = {
        pick(swap[l], line[LineEndpoints + 1u], line[LineEndpoints]),
        pick(swap[l], line[LineEndpoints], line[LineEndpoints + 1u]) };
    }

    ir::SsaDef planeMask = pick(mode.twoPlanes, shl(u32(0xffu), shl(mode.plane, u32(3u))), u32(0u));

    for (uint32_t e = 0u; e < 2u; e++)
      ends[0u][e] = ixor(ends[0u][e], iand(ixor(ends[0u][e], ends[1u][e]), planeMask));

    // Both values of each channel, four values per word
    std::array<ir::SsaDef, 4u> values = { };

    for (uint32_t l = 0u; l < 2u; l++) {
      for (uint32_t i = 0u; i < 2u; i++) {
        values[2u * l + i] = ior(
          ior(bits(ends[l][0u], 16u * i, 8u), shl(bits(ends[l][1u], 16u * i, 8u), u32(8u))),
          ior(shl(bits(ends[l][0u], 16u * i + 8u, 8u), u32(16u)), shl(bits(ends[l][1u], 16u * i + 8u, 8u), u32(24u))));
      }
    }

    // The second subset follows after six or eight values
    ir::SsaDef secondLo = values[2u];
    ir::SsaDef secondHi = values[3u];
    values[1u] = pick(mode.hasAlpha, values[1u], ior(bits(values[1u], 0u, 16u), shl(secondLo, u32(16u))));
    values[2u] = pick(mode.hasAlpha, secondLo, ior(shr(secondLo, u32(16u)), shl(secondHi, u32(16u))));

    // Color, scale and the two alpha values
    values[0u] = pick(mode.scaled, ior(bits(ends[0u][1u], 0u, 24u), shl(first[LineScale], u32(24u))), values[0u]);
    values[1u] = pick(mode.scaled, ior(shr(ends[0u][0u], u32(24u)), shl(shr(ends[0u][1u], u32(24u)), u32(8u))), values[1u]);

    ir::SsaDef valueCount = shl(pick(mode.hasAlpha, u32(4u), u32(3u)), pick(mode.twoSubsets, u32(2u), u32(1u)));

    Values words = packSequence(mode.endpoints, valueCount, pick(mode.twoSubsets, u32(29u), u32(17u)), part, [&] (ir::SsaDef i) {
      ir::SsaDef inOdd = ieq(iand(shr(i, u32(2u)), u32(1u)), u32(1u));
      ir::SsaDef inHigh = ieq(shr(i, u32(3u)), u32(1u));
      ir::SsaDef word = pick(inHigh, pick(inOdd, values[3u], values[2u]), pick(inOdd, values[1u], values[0u]));
      return iand(shr(word, shl(iand(i, u32(3u)), u32(3u))), u32(0xffu));
    });

    // Two planes take turns, two subsets each have the weights of their texels.
    // Weights are stored from the end of the block, in reverse bit order.
    ir::SsaDef weightCount = pick(mode.twoPlanes, u32(32u), u32(16u));

    Values weightWords = packSequence(mode.weights, weightCount, u32(0u), part, [&] (ir::SsaDef i) {
      ir::SsaDef texel = pick(mode.twoPlanes, shr(i, u32(1u)), i);
      ir::SsaDef subset = pick(mode.twoSubsets, getBit(mode.partition, i), u32(0u));
      ir::SsaDef isSecond = ieq(pick(mode.twoPlanes, iand(i, u32(1u)), subset), u32(1u));
      ir::SsaDef inFirst = ieq(shr(texel, u32(3u)), u32(0u));

      ir::SsaDef word = pick(isSecond,
        pick(inFirst, second[LineWeights], second[LineWeights + 1u]),
        pick(inFirst, first[LineWeights], first[LineWeights + 1u]));
      ir::SsaDef index = iand(shr(word, shl(iand(texel, u32(7u)), u32(2u))), u32(0xfu));
      return pick(pick(isSecond, swap[1u], swap[0u]), isub(mode.weights.maxIndex, index), index);
    });

    for (uint32_t i = 0u; i < 4u; i++)
      words[i] = ior(words[i], m_builder.add(ir::Op::IBitReverse(ir::ScalarType::eU32, weightWords[3u - i])));

    ir::SsaDef endpointMode = bits(mode.info, 14u, 4u);
    ir::SsaDef header = pick(mode.twoSubsets,
      ior(u32(1u << 11u), ior(shl(bits(mode.partition, 16u, 10u), u32(13u)), shl(endpointMode, u32(25u)))),
      shl(endpointMode, u32(13u)));
    words[0u] = ior(words[0u], ior(bits(mode.info, 18u, 11u), header));

    // The channel of the second plane goes right below the weights
    ir::SsaDef weightBits = iadd(shl(mode.weights.bitCount, u32(5u)), pick(mode.weights.hasTrits, u32(52u), u32(0u)));
    insertBits(words, pick(mode.twoPlanes, mode.plane, u32(0u)), isub(u32(126u), weightBits));

    return words;
  }


  DxvkAstcEncoder::Values DxvkAstcEncoder::packSequence(const Quantization& quantization,
      ir::SsaDef count, ir::SsaDef base, ir::SsaDef part,
      const std::function<ir::SsaDef (ir::SsaDef)>& getIndex) {
    ir::SsaDef lowMask = isub(shl(u32(1u), quantization.bitCount), u32(1u));

    // The parts take turns with the groups. Those past the end are zero.
    ir::SsaDef groupCount = m_builder.add(ir::Op::UDiv(ir::ScalarType::eU32,
      iadd(count, u32(5u * BlockInvocationCount - 1u)), u32(5u * BlockInvocationCount)));

    // Groups of five values share eight bits for their trits. These are
    // the offsets of those that follow the low bits of each value.
    auto getTritOffset = [&] (ir::SsaDef i) {
      return iand(shr(u32(0x875420u), shl(i, u32(2u))), u32(0xfu));
    };

    return loop(groupCount, Values(4u, u32(0u)), [&] (ir::SsaDef i, Values& words) {
      ir::SsaDef group = iadd(imul(i, u32(BlockInvocationCount)), part);
      ir::SsaDef firstIndex = imul(group, u32(5u));
      ir::SsaDef firstBit = iadd(base, iadd(imul(firstIndex, quantization.bitCount),
        pick(quantization.hasTrits, shl(group, u32(3u)), u32(0u))));

      Values values = words;
      values.push_back(u32(0u));  // Trits as a base three number
      values.push_back(u32(1u));  // Place value of the next one

      values = loop(u32(5u), values, [&] (ir::SsaDef i, Values& values) {
        ir::SsaDef index = iadd(firstIndex, i);
        ir::SsaDef used = m_builder.add(ir::Op::ULt(ir::ScalarType::eBool, index, count));
        ir::SsaDef level = pick(used, getIndex(index), u32(0u));
        ir::SsaDef code = pick(used, bits(loadLevel(quantization, level), 8u, 8u), u32(0u));

        ir::SsaDef offset = iadd(iadd(firstBit, imul(i, quantization.bitCount)),
          pick(quantization.hasTrits, getTritOffset(i), u32(0u)));
        insertBits(values, iand(code, lowMask), offset);

        values[4u] = iadd(values[4u], imul(shr(code, quantization.bitCount), values[5u]));
        values[5u] = imul(values[5u], u32(3u));
      });

      ir::SsaDef trits = lookup(m_tritTable, shr(values[4u], u32(2u)));
      trits = iand(shr(trits, shl(iand(values[4u], u32(3u)), u32(3u))), u32(0xffu));
      trits = pick(quantization.hasTrits, trits, u32(0u));

      values.resize(4u);

      words = loop(u32(5u), values, [&] (ir::SsaDef i, Values& values) {
        ir::SsaDef begin = getTritOffset(i);
        ir::SsaDef size = isub(getTritOffset(iadd(i, u32(1u))), begin);
        ir::SsaDef offset = iadd(iadd(firstBit, imul(iadd(i, u32(1u)), quantization.bitCount)), begin);
        insertBits(values, m_builder.add(ir::Op::UBitExtract(ir::ScalarType::eU32, trits, begin, size)), offset);
      });
    });
  }


  void DxvkAstcEncoder::insertBits(Values& words, ir::SsaDef value, ir::SsaDef offset) {
    ir::SsaDef word = shr(offset, u32(5u));
    ir::SsaDef shift = iand(offset, u32(31u));

    // Shift twice since a shift by 32 is undefined
    ir::SsaDef lo = shl(value, shift);
    ir::SsaDef hi = shr(shr(value, u32(1u)), isub(u32(31u), shift));

    for (uint32_t i = 0u; i < 4u; i++) {
      words[i] = ior(words[i], pick(ieq(word, u32(i)), lo, u32(0u)));

      if (i)
        words[i] = ior(words[i], pick(ieq(word, u32(i - 1u)), hi, u32(0u)));
    }
  }


  DxvkAstcEncoder::Values DxvkAstcEncoder::loop(ir::SsaDef count, const Values& values,
      const std::function<void (ir::SsaDef, Values&)>& body) {
    return m_helper.emitLoop(m_builder, count, values, body);
  }


  ir::SsaDef DxvkAstcEncoder::loadTexel(ir::SsaDef index) {
    return m_builder.add(ir::Op::LdsLoad(ir::ScalarType::eU32, m_texels, iadd(m_firstTexel, index)));
  }


  DxvkAstcEncoder::Color DxvkAstcEncoder::loadColor(const LineInfo& info, ir::SsaDef index) {
    ir::SsaDef texel = loadTexel(index);
    Color result = { };

    for (uint32_t c = 0u; c < 4u; c++)
      result[c] = fmul(toF32(bits(texel, 8u * c, 8u)), info.channels[c]);

    return result;
  }


  ir::SsaDef DxvkAstcEncoder::getBit(ir::SsaDef mask, ir::SsaDef index) {
    return iand(shr(mask, index), u32(1u));
  }


  ir::SsaDef DxvkAstcEncoder::getMember(const LineInfo& info, ir::SsaDef index) {
    return toF32(getBit(info.members, index));
  }


  DxvkAstcEncoder::Color DxvkAstcEncoder::normalize(const Color& value) {
    ir::SsaDef length = f32(0.0f);

    for (uint32_t c = 0u; c < 4u; c++) {
      length = m_builder.add(ir::Op::FMax(ir::ScalarType::eF32, length,
        m_builder.add(ir::Op::FAbs(ir::ScalarType::eF32, value[c]))));
    }

    ir::SsaDef inverse = fdivOrZero(f32(1.0f), length, 1.0e-6f);
    Color result = { };

    for (uint32_t c = 0u; c < 4u; c++)
      result[c] = fmul(value[c], inverse);

    return result;
  }


  DxvkAstcEncoder::Quantization DxvkAstcEncoder::loadQuantization(ir::SsaDef index) {
    ir::SsaDef info = lookup(m_quantizationTable, index);

    Quantization result = { };
    result.maxIndex = bits(info, 0u, 9u);
    result.tableOffset = bits(info, 9u, 11u);
    result.bitCount = bits(info, 20u, 4u);
    result.hasTrits = ieq(bits(info, 24u, 1u), u32(1u));
    return result;
  }


  ir::SsaDef DxvkAstcEncoder::loadLevel(const Quantization& quantization, ir::SsaDef index) {
    ir::SsaDef entry = iadd(quantization.tableOffset, index);
    ir::SsaDef pair = lookup(m_levelTable, shr(entry, u32(1u)));
    return iand(shr(pair, shl(iand(entry, u32(1u)), u32(4u))), u32(0xffffu));
  }


  template<size_t N>
  ir::SsaDef DxvkAstcEncoder::declareTable(const std::array<uint32_t, N>& table) {
    ir::Op constant(ir::OpCode::eConstant, ir::Type(ir::ScalarType::eU32).addArrayDimension(N));

    for (uint32_t value : table)
      constant.addOperand(value);

    return m_builder.add(std::move(constant));
  }


  ir::SsaDef DxvkAstcEncoder::lookup(ir::SsaDef table, ir::SsaDef index) {
    return m_builder.add(ir::Op::ConstantLoad(ir::ScalarType::eU32, table, index));
  }


  ir::SsaDef DxvkAstcEncoder::dot(const Color& a, const Color& b) {
    ir::SsaDef result = fmul(a[0u], b[0u]);

    for (uint32_t c = 1u; c < 4u; c++)
      result = fmad(a[c], b[c], result);

    return result;
  }


  ir::SsaDef DxvkAstcEncoder::u32(uint32_t value) {
    return m_builder.makeConstant(value);
  }


  ir::SsaDef DxvkAstcEncoder::f32(float value) {
    return m_builder.makeConstant(value);
  }


  ir::SsaDef DxvkAstcEncoder::fadd(ir::SsaDef a, ir::SsaDef b) {
    return m_builder.add(ir::Op::FAdd(ir::ScalarType::eF32, a, b));
  }


  ir::SsaDef DxvkAstcEncoder::fsub(ir::SsaDef a, ir::SsaDef b) {
    return m_builder.add(ir::Op::FSub(ir::ScalarType::eF32, a, b));
  }


  ir::SsaDef DxvkAstcEncoder::fmul(ir::SsaDef a, ir::SsaDef b) {
    return m_builder.add(ir::Op::FMul(ir::ScalarType::eF32, a, b));
  }


  ir::SsaDef DxvkAstcEncoder::fmad(ir::SsaDef a, ir::SsaDef b, ir::SsaDef c) {
    return m_builder.add(ir::Op::FMad(ir::ScalarType::eF32, a, b, c));
  }


  ir::SsaDef DxvkAstcEncoder::fdivOrZero(ir::SsaDef a, ir::SsaDef b, float minimum) {
    ir::SsaDef valid = flt(f32(minimum), b);
    return pick(valid, m_builder.add(ir::Op::FDiv(ir::ScalarType::eF32, a, pick(valid, b, f32(1.0f)))), f32(0.0f));
  }


  ir::SsaDef DxvkAstcEncoder::saturate(ir::SsaDef a) {
    return m_builder.add(ir::Op::FClamp(ir::ScalarType::eF32, a, f32(0.0f), f32(1.0f)));
  }


  ir::SsaDef DxvkAstcEncoder::roundToU32(ir::SsaDef a) {
    return m_builder.add(ir::Op::ConvertFtoI(ir::ScalarType::eU32, fadd(a, f32(0.5f))));
  }


  ir::SsaDef DxvkAstcEncoder::toF32(ir::SsaDef a) {
    return m_builder.add(ir::Op::ConvertItoF(ir::ScalarType::eF32, a));
  }


  ir::SsaDef DxvkAstcEncoder::iadd(ir::SsaDef a, ir::SsaDef b) {
    return m_builder.add(ir::Op::IAdd(ir::ScalarType::eU32, a, b));
  }


  ir::SsaDef DxvkAstcEncoder::isub(ir::SsaDef a, ir::SsaDef b) {
    return m_builder.add(ir::Op::ISub(ir::ScalarType::eU32, a, b));
  }


  ir::SsaDef DxvkAstcEncoder::imul(ir::SsaDef a, ir::SsaDef b) {
    return m_builder.add(ir::Op::IMul(ir::ScalarType::eU32, a, b));
  }


  ir::SsaDef DxvkAstcEncoder::iand(ir::SsaDef a, ir::SsaDef b) {
    return m_builder.add(ir::Op::IAnd(ir::ScalarType::eU32, a, b));
  }


  ir::SsaDef DxvkAstcEncoder::ior(ir::SsaDef a, ir::SsaDef b) {
    return m_builder.add(ir::Op::IOr(ir::ScalarType::eU32, a, b));
  }


  ir::SsaDef DxvkAstcEncoder::ixor(ir::SsaDef a, ir::SsaDef b) {
    return m_builder.add(ir::Op::IXor(ir::ScalarType::eU32, a, b));
  }


  ir::SsaDef DxvkAstcEncoder::shl(ir::SsaDef a, ir::SsaDef b) {
    return m_builder.add(ir::Op::IShl(ir::ScalarType::eU32, a, b));
  }


  ir::SsaDef DxvkAstcEncoder::shr(ir::SsaDef a, ir::SsaDef b) {
    return m_builder.add(ir::Op::UShr(ir::ScalarType::eU32, a, b));
  }


  ir::SsaDef DxvkAstcEncoder::bits(ir::SsaDef a, uint32_t offset, uint32_t count) {
    return m_builder.add(ir::Op::UBitExtract(ir::ScalarType::eU32, a, u32(offset), u32(count)));
  }


  ir::SsaDef DxvkAstcEncoder::ieq(ir::SsaDef a, ir::SsaDef b) {
    return m_builder.add(ir::Op::IEq(ir::ScalarType::eBool, a, b));
  }


  ir::SsaDef DxvkAstcEncoder::flt(ir::SsaDef a, ir::SsaDef b) {
    return m_builder.add(ir::Op::FLt(ir::ScalarType::eBool, a, b));
  }


  ir::SsaDef DxvkAstcEncoder::both(ir::SsaDef a, ir::SsaDef b) {
    return m_builder.add(ir::Op::BAnd(ir::ScalarType::eBool, a, b));
  }


  ir::SsaDef DxvkAstcEncoder::negate(ir::SsaDef a) {
    return m_builder.add(ir::Op::BNot(ir::ScalarType::eBool, a));
  }


  ir::SsaDef DxvkAstcEncoder::pick(ir::SsaDef cond, ir::SsaDef a, ir::SsaDef b) {
    return m_builder.add(ir::Op::Select(m_builder.getOp(a).getType(), cond, a, b));
  }

}
