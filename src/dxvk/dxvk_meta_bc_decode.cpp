#include "dxvk_meta_bc_decode.h"

namespace dxvk {

  DxvkBcDecoder::DxvkBcDecoder(ir::Builder& builder, DxvkBuiltInShader& helper)
  : m_builder(builder), m_helper(helper) {

  }


  ir::SsaDef DxvkBcDecoder::decode(VkFormat format, ir::SsaDef block, ir::SsaDef texel) {
    // Texel index within the 4x4 block, row by row
    ir::SsaDef index = m_builder.add(ir::Op::IAdd(ir::ScalarType::eU32,
      m_builder.add(ir::Op::IMul(ir::ScalarType::eU32, component(texel, 1u), u32(4u))),
      component(texel, 0u)));

    ir::BasicType vec4(ir::ScalarType::eF32, 4u);

    switch (format) {
      case VK_FORMAT_BC1_RGB_UNORM_BLOCK:
      case VK_FORMAT_BC1_RGB_SRGB_BLOCK: {
        ir::SsaDef rgb = decodeColor(component(block, 0u), component(block, 1u), index, true, nullptr);
        return m_helper.emitConcatVector(m_builder, rgb, f32(1.0f));
      }

      case VK_FORMAT_BC1_RGBA_UNORM_BLOCK:
      case VK_FORMAT_BC1_RGBA_SRGB_BLOCK: {
        ir::SsaDef alpha = { };
        ir::SsaDef rgb = decodeColor(component(block, 0u), component(block, 1u), index, true, &alpha);
        return m_helper.emitConcatVector(m_builder, rgb, alpha);
      }

      case VK_FORMAT_BC2_UNORM_BLOCK:
      case VK_FORMAT_BC2_SRGB_BLOCK: {
        ir::SsaDef alpha = decodeExplicitAlpha(component(block, 0u), component(block, 1u), index);
        ir::SsaDef rgb = decodeColor(component(block, 2u), component(block, 3u), index, false, nullptr);
        return m_helper.emitConcatVector(m_builder, rgb, alpha);
      }

      case VK_FORMAT_BC3_UNORM_BLOCK:
      case VK_FORMAT_BC3_SRGB_BLOCK: {
        ir::SsaDef alpha = decodeRed(component(block, 0u), component(block, 1u), index, false);
        ir::SsaDef rgb = decodeColor(component(block, 2u), component(block, 3u), index, false, nullptr);
        return m_helper.emitConcatVector(m_builder, rgb, alpha);
      }

      case VK_FORMAT_BC4_UNORM_BLOCK:
      case VK_FORMAT_BC4_SNORM_BLOCK: {
        bool isSigned = format == VK_FORMAT_BC4_SNORM_BLOCK;
        ir::SsaDef r = decodeRed(component(block, 0u), component(block, 1u), index, isSigned);
        return m_builder.add(ir::Op::CompositeConstruct(vec4, r, f32(0.0f), f32(0.0f), f32(1.0f)));
      }

      case VK_FORMAT_BC5_UNORM_BLOCK:
      case VK_FORMAT_BC5_SNORM_BLOCK: {
        bool isSigned = format == VK_FORMAT_BC5_SNORM_BLOCK;
        ir::SsaDef r = decodeRed(component(block, 0u), component(block, 1u), index, isSigned);
        ir::SsaDef g = decodeRed(component(block, 2u), component(block, 3u), index, isSigned);
        return m_builder.add(ir::Op::CompositeConstruct(vec4, r, g, f32(0.0f), f32(1.0f)));
      }

      default:
        Logger::err(str::format("DxvkBcDecoder: Unsupported format ", format));
        return m_builder.add(ir::Op::CompositeConstruct(vec4, f32(0.0f), f32(0.0f), f32(0.0f), f32(0.0f)));
    }
  }


  ir::SsaDef DxvkBcDecoder::decodeColor(ir::SsaDef lo, ir::SsaDef hi, ir::SsaDef index, bool allowTransparent, ir::SsaDef* alpha) {
    // Two RGB565 endpoints and two index bits per texel
    ir::BasicType vec3(ir::ScalarType::eF32, 3u);

    auto unpack565 = [&] (uint32_t shift) {
      return m_builder.add(ir::Op::CompositeConstruct(vec3,
        unpackUnorm(lo, shift + 11u, 5u),
        unpackUnorm(lo, shift + 5u, 6u),
        unpackUnorm(lo, shift + 0u, 5u)));
    };

    ir::SsaDef c0 = unpack565(0u);
    ir::SsaDef c1 = unpack565(16u);

    ir::SsaDef shift = m_builder.add(ir::Op::IMul(ir::ScalarType::eU32, index, u32(2u)));
    ir::SsaDef code = m_builder.add(ir::Op::UBitExtract(ir::ScalarType::eU32, hi, shift, u32(2u)));

    // Four-color mode unless the first endpoint is not greater; BC2 and BC3 always use it
    ir::SsaDef fourColor = m_builder.makeConstant(true);

    if (allowTransparent) {
      fourColor = m_builder.add(ir::Op::UGt(ir::ScalarType::eBool,
        m_builder.add(ir::Op::UBitExtract(ir::ScalarType::eU32, lo, u32(0u), u32(16u))),
        m_builder.add(ir::Op::UBitExtract(ir::ScalarType::eU32, lo, u32(16u), u32(16u)))));
    }

    ir::SsaDef weight2 = m_builder.add(ir::Op::Select(ir::ScalarType::eF32, fourColor, f32(1.0f / 3.0f), f32(0.5f)));
    ir::SsaDef weight3 = m_builder.add(ir::Op::Select(ir::ScalarType::eF32, fourColor, f32(2.0f / 3.0f), f32(0.0f)));

    ir::SsaDef weight = m_builder.add(ir::Op::Select(ir::ScalarType::eF32,
      m_builder.add(ir::Op::IEq(ir::ScalarType::eBool, code, u32(1u))), f32(1.0f), f32(0.0f)));
    weight = m_builder.add(ir::Op::Select(ir::ScalarType::eF32,
      m_builder.add(ir::Op::IEq(ir::ScalarType::eBool, code, u32(2u))), weight2, weight));
    weight = m_builder.add(ir::Op::Select(ir::ScalarType::eF32,
      m_builder.add(ir::Op::IEq(ir::ScalarType::eBool, code, u32(3u))), weight3, weight));

    ir::SsaDef color = lerp(c0, c1, m_helper.emitReplicateScalar(m_builder, ir::BasicType(ir::ScalarType::eF32, 3u), weight));

    // Code 3 in three-color mode is transparent black
    ir::SsaDef transparent = m_builder.add(ir::Op::BAnd(ir::ScalarType::eBool,
      m_builder.add(ir::Op::BNot(ir::ScalarType::eBool, fourColor)),
      m_builder.add(ir::Op::IEq(ir::ScalarType::eBool, code, u32(3u)))));

    if (alpha)
      *alpha = m_builder.add(ir::Op::Select(ir::ScalarType::eF32, transparent, f32(0.0f), f32(1.0f)));

    ir::SsaDef black = m_builder.add(ir::Op::CompositeConstruct(vec3, f32(0.0f), f32(0.0f), f32(0.0f)));
    ir::SsaDef transparent3 = m_helper.emitReplicateScalar(m_builder, ir::BasicType(ir::ScalarType::eBool, 3u), transparent);
    return m_builder.add(ir::Op::Select(vec3, transparent3, black, color));
  }


  ir::SsaDef DxvkBcDecoder::decodeRed(ir::SsaDef lo, ir::SsaDef hi, ir::SsaDef index, bool isSigned) {
    // Two 8-bit endpoints and three index bits per texel
    ir::SsaDef r0;
    ir::SsaDef r1;
    ir::SsaDef eightValues;

    if (isSigned) {
      ir::SsaDef s0 = m_builder.add(ir::Op::SBitExtract(ir::ScalarType::eI32, lo, u32(0u), u32(8u)));
      ir::SsaDef s1 = m_builder.add(ir::Op::SBitExtract(ir::ScalarType::eI32, lo, u32(8u), u32(8u)));
      eightValues = m_builder.add(ir::Op::SGt(ir::ScalarType::eBool, s0, s1));

      auto toFloat = [&] (ir::SsaDef s) {
        ir::SsaDef f = m_builder.add(ir::Op::ConvertItoF(ir::ScalarType::eF32, s));
        f = m_builder.add(ir::Op::FMul(ir::ScalarType::eF32, f, f32(1.0f / 127.0f)));
        return m_builder.add(ir::Op::FMax(ir::ScalarType::eF32, f, f32(-1.0f)));
      };

      r0 = toFloat(s0);
      r1 = toFloat(s1);
    } else {
      ir::SsaDef u0 = m_builder.add(ir::Op::UBitExtract(ir::ScalarType::eU32, lo, u32(0u), u32(8u)));
      ir::SsaDef u1 = m_builder.add(ir::Op::UBitExtract(ir::ScalarType::eU32, lo, u32(8u), u32(8u)));
      eightValues = m_builder.add(ir::Op::UGt(ir::ScalarType::eBool, u0, u1));

      r0 = unpackUnorm(lo, 0u, 8u);
      r1 = unpackUnorm(lo, 8u, 8u);
    }

    ir::SsaDef offset = m_builder.add(ir::Op::IAdd(ir::ScalarType::eU32,
      m_builder.add(ir::Op::IMul(ir::ScalarType::eU32, index, u32(3u))), u32(16u)));
    ir::SsaDef code = extractBits64(lo, hi, offset, 3u);

    // Code 0 and 1 are the endpoints, 2 and up interpolate from the first
    // to the second over 7 steps, or over 5 steps with 6 and 7 the extremes
    ir::SsaDef codeF = m_builder.add(ir::Op::ConvertItoF(ir::ScalarType::eF32, code));
    ir::SsaDef stepsF = m_builder.add(ir::Op::Select(ir::ScalarType::eF32, eightValues, f32(1.0f / 7.0f), f32(1.0f / 5.0f)));

    ir::SsaDef t = m_builder.add(ir::Op::FMul(ir::ScalarType::eF32,
      m_builder.add(ir::Op::FSub(ir::ScalarType::eF32, codeF, f32(1.0f))), stepsF));
    t = m_builder.add(ir::Op::Select(ir::ScalarType::eF32,
      m_builder.add(ir::Op::IEq(ir::ScalarType::eBool, code, u32(0u))), f32(0.0f), t));
    t = m_builder.add(ir::Op::Select(ir::ScalarType::eF32,
      m_builder.add(ir::Op::IEq(ir::ScalarType::eBool, code, u32(1u))), f32(1.0f), t));

    ir::SsaDef value = lerp(r0, r1, t);

    ir::SsaDef six = m_builder.add(ir::Op::BAnd(ir::ScalarType::eBool,
      m_builder.add(ir::Op::BNot(ir::ScalarType::eBool, eightValues)),
      m_builder.add(ir::Op::IEq(ir::ScalarType::eBool, code, u32(6u)))));
    ir::SsaDef seven = m_builder.add(ir::Op::BAnd(ir::ScalarType::eBool,
      m_builder.add(ir::Op::BNot(ir::ScalarType::eBool, eightValues)),
      m_builder.add(ir::Op::IEq(ir::ScalarType::eBool, code, u32(7u)))));

    value = m_builder.add(ir::Op::Select(ir::ScalarType::eF32, six, f32(isSigned ? -1.0f : 0.0f), value));
    value = m_builder.add(ir::Op::Select(ir::ScalarType::eF32, seven, f32(1.0f), value));
    return value;
  }


  ir::SsaDef DxvkBcDecoder::decodeExplicitAlpha(ir::SsaDef lo, ir::SsaDef hi, ir::SsaDef index) {
    ir::SsaDef offset = m_builder.add(ir::Op::IMul(ir::ScalarType::eU32, index, u32(4u)));
    ir::SsaDef code = extractBits64(lo, hi, offset, 4u);

    ir::SsaDef value = m_builder.add(ir::Op::ConvertItoF(ir::ScalarType::eF32, code));
    return m_builder.add(ir::Op::FMul(ir::ScalarType::eF32, value, f32(1.0f / 15.0f)));
  }


  ir::SsaDef DxvkBcDecoder::extractBits64(ir::SsaDef lo, ir::SsaDef hi, ir::SsaDef offset, uint32_t count) {
    // Bits may straddle the two words; shift amounts stay below 32
    ir::SsaDef inHi = m_builder.add(ir::Op::UGe(ir::ScalarType::eBool, offset, u32(32u)));

    ir::SsaDef loShift = m_builder.add(ir::Op::UMin(ir::ScalarType::eU32, offset, u32(31u)));
    ir::SsaDef hiShift = m_builder.add(ir::Op::ISub(ir::ScalarType::eU32,
      m_builder.add(ir::Op::UMax(ir::ScalarType::eU32, offset, u32(32u))), u32(32u)));
    ir::SsaDef carryShift = m_builder.add(ir::Op::UMin(ir::ScalarType::eU32,
      m_builder.add(ir::Op::ISub(ir::ScalarType::eU32, u32(32u), loShift)), u32(31u)));

    ir::SsaDef fromLo = m_builder.add(ir::Op::IOr(ir::ScalarType::eU32,
      m_builder.add(ir::Op::UShr(ir::ScalarType::eU32, lo, loShift)),
      m_builder.add(ir::Op::IShl(ir::ScalarType::eU32, hi, carryShift))));
    ir::SsaDef fromHi = m_builder.add(ir::Op::UShr(ir::ScalarType::eU32, hi, hiShift));

    ir::SsaDef bits = m_builder.add(ir::Op::Select(ir::ScalarType::eU32, inHi, fromHi, fromLo));
    return m_builder.add(ir::Op::IAnd(ir::ScalarType::eU32, bits, u32((1u << count) - 1u)));
  }


  ir::SsaDef DxvkBcDecoder::unpackUnorm(ir::SsaDef value, uint32_t offset, uint32_t count) {
    ir::SsaDef bits = m_builder.add(ir::Op::UBitExtract(ir::ScalarType::eU32, value, u32(offset), u32(count)));
    ir::SsaDef result = m_builder.add(ir::Op::ConvertItoF(ir::ScalarType::eF32, bits));
    return m_builder.add(ir::Op::FMul(ir::ScalarType::eF32, result, f32(1.0f / float((1u << count) - 1u))));
  }


  ir::SsaDef DxvkBcDecoder::component(ir::SsaDef vector, uint32_t index) {
    return m_helper.emitExtractVector(m_builder, vector, index, 1u);
  }


  ir::SsaDef DxvkBcDecoder::u32(uint32_t value) {
    return m_builder.makeConstant(value);
  }


  ir::SsaDef DxvkBcDecoder::f32(float value) {
    return m_builder.makeConstant(value);
  }


  ir::SsaDef DxvkBcDecoder::lerp(ir::SsaDef a, ir::SsaDef b, ir::SsaDef t) {
    ir::Type type = m_builder.getOp(a).getType();
    ir::SsaDef diff = m_builder.add(ir::Op::FSub(type, b, a));
    return m_builder.add(ir::Op::FMad(type, diff, t, a));
  }

}
