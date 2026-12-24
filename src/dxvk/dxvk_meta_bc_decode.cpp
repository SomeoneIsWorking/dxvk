#include "dxvk_meta_bc_decode.h"

namespace dxvk {

  // BC7 mode layout: subsets, partition, rotation and index selection bits,
  // color and alpha bits, per-endpoint and shared p-bits, index bits
  constexpr uint32_t bc7Mode(uint32_t ns, uint32_t pb, uint32_t rb, uint32_t isb, uint32_t cb,
      uint32_t ab, uint32_t epb, uint32_t spb, uint32_t ib, uint32_t ib2) {
    return ns | (pb << 2u) | (rb << 5u) | (isb << 7u) | (cb << 8u) | (ab << 12u)
      | (epb << 16u) | (spb << 17u) | (ib << 18u) | (ib2 << 21u);
  }

  // Mode 8 stands for a block without a mode bit
  inline constexpr std::array<uint32_t, 9> Bc7Modes = {
    bc7Mode(3u, 4u, 0u, 0u, 4u, 0u, 1u, 0u, 3u, 0u),
    bc7Mode(2u, 6u, 0u, 0u, 6u, 0u, 0u, 1u, 3u, 0u),
    bc7Mode(3u, 6u, 0u, 0u, 5u, 0u, 0u, 0u, 2u, 0u),
    bc7Mode(2u, 6u, 0u, 0u, 7u, 0u, 1u, 0u, 2u, 0u),
    bc7Mode(1u, 0u, 2u, 1u, 5u, 6u, 0u, 0u, 2u, 3u),
    bc7Mode(1u, 0u, 2u, 0u, 7u, 8u, 0u, 0u, 2u, 2u),
    bc7Mode(1u, 0u, 0u, 0u, 7u, 7u, 1u, 0u, 4u, 0u),
    bc7Mode(2u, 6u, 0u, 0u, 5u, 5u, 1u, 0u, 2u, 0u),
    bc7Mode(1u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u),
  };

  // Interpolation weights for 2, 3 and 4 index bits, starting at (1 << bits) - 4
  inline constexpr std::array<uint32_t, 28> Bc7Weights = {
    0u, 21u, 43u, 64u,
    0u, 9u, 18u, 27u, 37u, 46u, 55u, 64u,
    0u, 4u, 9u, 13u, 17u, 21u, 26u, 30u, 34u, 38u, 43u, 47u, 51u, 55u, 60u, 64u,
  };

  // BC6H mode layout: base and delta bits per channel, two regions,
  // deltas relative to the base, header bits before the indices
  constexpr uint32_t bc6Mode(uint32_t w, uint32_t dr, uint32_t dg, uint32_t db,
      uint32_t two, uint32_t transform, uint32_t header) {
    return w | (dr << 5u) | (dg << 9u) | (db << 13u) | (two << 17u) | (transform << 18u) | (header << 19u);
  }

  // A run of header bits that lands in consecutive bits of one endpoint field:
  // field 4 * channel + endpoint, or 12 for the partition
  constexpr uint32_t bc6Run(uint32_t position, uint32_t field, uint32_t bit, uint32_t length) {
    return position | (field << 7u) | (bit << 11u) | (length << 15u);
  }

  inline constexpr uint32_t Bc6RunsPerMode = 24u;

  // Mode index by the 2- or 5-bit mode value, then each mode's layout and header
  // runs; mode 14 stands for a reserved mode. Runs derived from bcdec's BC6H reader.
  inline constexpr std::array<uint32_t, 32> Bc6ModeIndex = {
    0u, 1u, 2u, 10u, 14u, 14u, 3u, 11u, 14u, 14u, 4u, 12u, 14u, 14u, 5u, 13u,
    14u, 14u, 6u, 14u, 14u, 14u, 7u, 14u, 14u, 14u, 8u, 14u, 14u, 14u, 9u, 14u,
  };

  inline constexpr std::array<uint32_t, 15> Bc6Modes = {
    bc6Mode(10u, 5u, 5u, 5u, 1u, 1u, 82u),
    bc6Mode(7u, 6u, 6u, 6u, 1u, 1u, 82u),
    bc6Mode(11u, 5u, 4u, 4u, 1u, 1u, 82u),
    bc6Mode(11u, 4u, 5u, 4u, 1u, 1u, 82u),
    bc6Mode(11u, 4u, 4u, 5u, 1u, 1u, 82u),
    bc6Mode(9u, 5u, 5u, 5u, 1u, 1u, 82u),
    bc6Mode(8u, 6u, 5u, 5u, 1u, 1u, 82u),
    bc6Mode(8u, 5u, 6u, 5u, 1u, 1u, 82u),
    bc6Mode(8u, 5u, 5u, 6u, 1u, 1u, 82u),
    bc6Mode(6u, 6u, 6u, 6u, 1u, 0u, 82u),
    bc6Mode(10u, 10u, 10u, 10u, 0u, 0u, 65u),
    bc6Mode(11u, 9u, 9u, 9u, 0u, 1u, 65u),
    bc6Mode(12u, 8u, 8u, 8u, 0u, 1u, 65u),
    bc6Mode(16u, 4u, 4u, 4u, 0u, 1u, 65u),
    bc6Mode(0u, 0u, 0u, 0u, 0u, 0u, 0u),
  };

  inline constexpr std::array<uint32_t, 360> Bc6Runs = {
    bc6Run(2u, 6u, 4u, 1u), bc6Run(3u, 10u, 4u, 1u), bc6Run(4u, 11u, 4u, 1u), bc6Run(5u, 0u, 0u, 10u),
    bc6Run(15u, 4u, 0u, 10u), bc6Run(25u, 8u, 0u, 10u), bc6Run(35u, 1u, 0u, 5u), bc6Run(40u, 7u, 4u, 1u),
    bc6Run(41u, 6u, 0u, 4u), bc6Run(45u, 5u, 0u, 5u), bc6Run(50u, 11u, 0u, 1u), bc6Run(51u, 7u, 0u, 4u),
    bc6Run(55u, 9u, 0u, 5u), bc6Run(60u, 11u, 1u, 1u), bc6Run(61u, 10u, 0u, 4u), bc6Run(65u, 2u, 0u, 5u),
    bc6Run(70u, 11u, 2u, 1u), bc6Run(71u, 3u, 0u, 5u), bc6Run(76u, 11u, 3u, 1u), bc6Run(77u, 12u, 0u, 5u),
    0u, 0u, 0u, 0u,
    bc6Run(2u, 6u, 5u, 1u), bc6Run(3u, 7u, 4u, 2u), bc6Run(5u, 0u, 0u, 7u), bc6Run(12u, 11u, 0u, 2u),
    bc6Run(14u, 10u, 4u, 1u), bc6Run(15u, 4u, 0u, 7u), bc6Run(22u, 10u, 5u, 1u), bc6Run(23u, 11u, 2u, 1u),
    bc6Run(24u, 6u, 4u, 1u), bc6Run(25u, 8u, 0u, 7u), bc6Run(32u, 11u, 3u, 1u), bc6Run(33u, 11u, 5u, 1u),
    bc6Run(34u, 11u, 4u, 1u), bc6Run(35u, 1u, 0u, 6u), bc6Run(41u, 6u, 0u, 4u), bc6Run(45u, 5u, 0u, 6u),
    bc6Run(51u, 7u, 0u, 4u), bc6Run(55u, 9u, 0u, 6u), bc6Run(61u, 10u, 0u, 4u), bc6Run(65u, 2u, 0u, 6u),
    bc6Run(71u, 3u, 0u, 6u), bc6Run(77u, 12u, 0u, 5u), 0u, 0u,
    bc6Run(5u, 0u, 0u, 10u), bc6Run(15u, 4u, 0u, 10u), bc6Run(25u, 8u, 0u, 10u), bc6Run(35u, 1u, 0u, 5u),
    bc6Run(40u, 0u, 10u, 1u), bc6Run(41u, 6u, 0u, 4u), bc6Run(45u, 5u, 0u, 4u), bc6Run(49u, 4u, 10u, 1u),
    bc6Run(50u, 11u, 0u, 1u), bc6Run(51u, 7u, 0u, 4u), bc6Run(55u, 9u, 0u, 4u), bc6Run(59u, 8u, 10u, 1u),
    bc6Run(60u, 11u, 1u, 1u), bc6Run(61u, 10u, 0u, 4u), bc6Run(65u, 2u, 0u, 5u), bc6Run(70u, 11u, 2u, 1u),
    bc6Run(71u, 3u, 0u, 5u), bc6Run(76u, 11u, 3u, 1u), bc6Run(77u, 12u, 0u, 5u), 0u,
    0u, 0u, 0u, 0u,
    bc6Run(5u, 0u, 0u, 10u), bc6Run(15u, 4u, 0u, 10u), bc6Run(25u, 8u, 0u, 10u), bc6Run(35u, 1u, 0u, 4u),
    bc6Run(39u, 0u, 10u, 1u), bc6Run(40u, 7u, 4u, 1u), bc6Run(41u, 6u, 0u, 4u), bc6Run(45u, 5u, 0u, 5u),
    bc6Run(50u, 4u, 10u, 1u), bc6Run(51u, 7u, 0u, 4u), bc6Run(55u, 9u, 0u, 4u), bc6Run(59u, 8u, 10u, 1u),
    bc6Run(60u, 11u, 1u, 1u), bc6Run(61u, 10u, 0u, 4u), bc6Run(65u, 2u, 0u, 4u), bc6Run(69u, 11u, 0u, 1u),
    bc6Run(70u, 11u, 2u, 1u), bc6Run(71u, 3u, 0u, 4u), bc6Run(75u, 6u, 4u, 1u), bc6Run(76u, 11u, 3u, 1u),
    bc6Run(77u, 12u, 0u, 5u), 0u, 0u, 0u,
    bc6Run(5u, 0u, 0u, 10u), bc6Run(15u, 4u, 0u, 10u), bc6Run(25u, 8u, 0u, 10u), bc6Run(35u, 1u, 0u, 4u),
    bc6Run(39u, 0u, 10u, 1u), bc6Run(40u, 10u, 4u, 1u), bc6Run(41u, 6u, 0u, 4u), bc6Run(45u, 5u, 0u, 4u),
    bc6Run(49u, 4u, 10u, 1u), bc6Run(50u, 11u, 0u, 1u), bc6Run(51u, 7u, 0u, 4u), bc6Run(55u, 9u, 0u, 5u),
    bc6Run(60u, 8u, 10u, 1u), bc6Run(61u, 10u, 0u, 4u), bc6Run(65u, 2u, 0u, 4u), bc6Run(69u, 11u, 1u, 2u),
    bc6Run(71u, 3u, 0u, 4u), bc6Run(75u, 11u, 4u, 1u), bc6Run(76u, 11u, 3u, 1u), bc6Run(77u, 12u, 0u, 5u),
    0u, 0u, 0u, 0u,
    bc6Run(5u, 0u, 0u, 9u), bc6Run(14u, 10u, 4u, 1u), bc6Run(15u, 4u, 0u, 9u), bc6Run(24u, 6u, 4u, 1u),
    bc6Run(25u, 8u, 0u, 9u), bc6Run(34u, 11u, 4u, 1u), bc6Run(35u, 1u, 0u, 5u), bc6Run(40u, 7u, 4u, 1u),
    bc6Run(41u, 6u, 0u, 4u), bc6Run(45u, 5u, 0u, 5u), bc6Run(50u, 11u, 0u, 1u), bc6Run(51u, 7u, 0u, 4u),
    bc6Run(55u, 9u, 0u, 5u), bc6Run(60u, 11u, 1u, 1u), bc6Run(61u, 10u, 0u, 4u), bc6Run(65u, 2u, 0u, 5u),
    bc6Run(70u, 11u, 2u, 1u), bc6Run(71u, 3u, 0u, 5u), bc6Run(76u, 11u, 3u, 1u), bc6Run(77u, 12u, 0u, 5u),
    0u, 0u, 0u, 0u,
    bc6Run(5u, 0u, 0u, 8u), bc6Run(13u, 7u, 4u, 1u), bc6Run(14u, 10u, 4u, 1u), bc6Run(15u, 4u, 0u, 8u),
    bc6Run(23u, 11u, 2u, 1u), bc6Run(24u, 6u, 4u, 1u), bc6Run(25u, 8u, 0u, 8u), bc6Run(33u, 11u, 3u, 2u),
    bc6Run(35u, 1u, 0u, 6u), bc6Run(41u, 6u, 0u, 4u), bc6Run(45u, 5u, 0u, 5u), bc6Run(50u, 11u, 0u, 1u),
    bc6Run(51u, 7u, 0u, 4u), bc6Run(55u, 9u, 0u, 5u), bc6Run(60u, 11u, 1u, 1u), bc6Run(61u, 10u, 0u, 4u),
    bc6Run(65u, 2u, 0u, 6u), bc6Run(71u, 3u, 0u, 6u), bc6Run(77u, 12u, 0u, 5u), 0u,
    0u, 0u, 0u, 0u,
    bc6Run(5u, 0u, 0u, 8u), bc6Run(13u, 11u, 0u, 1u), bc6Run(14u, 10u, 4u, 1u), bc6Run(15u, 4u, 0u, 8u),
    bc6Run(23u, 6u, 5u, 1u), bc6Run(24u, 6u, 4u, 1u), bc6Run(25u, 8u, 0u, 8u), bc6Run(33u, 7u, 5u, 1u),
    bc6Run(34u, 11u, 4u, 1u), bc6Run(35u, 1u, 0u, 5u), bc6Run(40u, 7u, 4u, 1u), bc6Run(41u, 6u, 0u, 4u),
    bc6Run(45u, 5u, 0u, 6u), bc6Run(51u, 7u, 0u, 4u), bc6Run(55u, 9u, 0u, 5u), bc6Run(60u, 11u, 1u, 1u),
    bc6Run(61u, 10u, 0u, 4u), bc6Run(65u, 2u, 0u, 5u), bc6Run(70u, 11u, 2u, 1u), bc6Run(71u, 3u, 0u, 5u),
    bc6Run(76u, 11u, 3u, 1u), bc6Run(77u, 12u, 0u, 5u), 0u, 0u,
    bc6Run(5u, 0u, 0u, 8u), bc6Run(13u, 11u, 1u, 1u), bc6Run(14u, 10u, 4u, 1u), bc6Run(15u, 4u, 0u, 8u),
    bc6Run(23u, 10u, 5u, 1u), bc6Run(24u, 6u, 4u, 1u), bc6Run(25u, 8u, 0u, 8u), bc6Run(33u, 11u, 5u, 1u),
    bc6Run(34u, 11u, 4u, 1u), bc6Run(35u, 1u, 0u, 5u), bc6Run(40u, 7u, 4u, 1u), bc6Run(41u, 6u, 0u, 4u),
    bc6Run(45u, 5u, 0u, 5u), bc6Run(50u, 11u, 0u, 1u), bc6Run(51u, 7u, 0u, 4u), bc6Run(55u, 9u, 0u, 6u),
    bc6Run(61u, 10u, 0u, 4u), bc6Run(65u, 2u, 0u, 5u), bc6Run(70u, 11u, 2u, 1u), bc6Run(71u, 3u, 0u, 5u),
    bc6Run(76u, 11u, 3u, 1u), bc6Run(77u, 12u, 0u, 5u), 0u, 0u,
    bc6Run(5u, 0u, 0u, 6u), bc6Run(11u, 7u, 4u, 1u), bc6Run(12u, 11u, 0u, 2u), bc6Run(14u, 10u, 4u, 1u),
    bc6Run(15u, 4u, 0u, 6u), bc6Run(21u, 6u, 5u, 1u), bc6Run(22u, 10u, 5u, 1u), bc6Run(23u, 11u, 2u, 1u),
    bc6Run(24u, 6u, 4u, 1u), bc6Run(25u, 8u, 0u, 6u), bc6Run(31u, 7u, 5u, 1u), bc6Run(32u, 11u, 3u, 1u),
    bc6Run(33u, 11u, 5u, 1u), bc6Run(34u, 11u, 4u, 1u), bc6Run(35u, 1u, 0u, 6u), bc6Run(41u, 6u, 0u, 4u),
    bc6Run(45u, 5u, 0u, 6u), bc6Run(51u, 7u, 0u, 4u), bc6Run(55u, 9u, 0u, 6u), bc6Run(61u, 10u, 0u, 4u),
    bc6Run(65u, 2u, 0u, 6u), bc6Run(71u, 3u, 0u, 6u), bc6Run(77u, 12u, 0u, 5u), 0u,
    bc6Run(5u, 0u, 0u, 10u), bc6Run(15u, 4u, 0u, 10u), bc6Run(25u, 8u, 0u, 10u), bc6Run(35u, 1u, 0u, 10u),
    bc6Run(45u, 5u, 0u, 10u), bc6Run(55u, 9u, 0u, 10u), 0u, 0u,
    0u, 0u, 0u, 0u,
    0u, 0u, 0u, 0u,
    0u, 0u, 0u, 0u,
    0u, 0u, 0u, 0u,
    bc6Run(5u, 0u, 0u, 10u), bc6Run(15u, 4u, 0u, 10u), bc6Run(25u, 8u, 0u, 10u), bc6Run(35u, 1u, 0u, 9u),
    bc6Run(44u, 0u, 10u, 1u), bc6Run(45u, 5u, 0u, 9u), bc6Run(54u, 4u, 10u, 1u), bc6Run(55u, 9u, 0u, 9u),
    bc6Run(64u, 8u, 10u, 1u), 0u, 0u, 0u,
    0u, 0u, 0u, 0u,
    0u, 0u, 0u, 0u,
    0u, 0u, 0u, 0u,
    bc6Run(5u, 0u, 0u, 10u), bc6Run(15u, 4u, 0u, 10u), bc6Run(25u, 8u, 0u, 10u), bc6Run(35u, 1u, 0u, 8u),
    bc6Run(43u, 0u, 11u, 1u), bc6Run(44u, 0u, 10u, 1u), bc6Run(45u, 5u, 0u, 8u), bc6Run(53u, 4u, 11u, 1u),
    bc6Run(54u, 4u, 10u, 1u), bc6Run(55u, 9u, 0u, 8u), bc6Run(63u, 8u, 11u, 1u), bc6Run(64u, 8u, 10u, 1u),
    0u, 0u, 0u, 0u,
    0u, 0u, 0u, 0u,
    0u, 0u, 0u, 0u,
    bc6Run(5u, 0u, 0u, 10u), bc6Run(15u, 4u, 0u, 10u), bc6Run(25u, 8u, 0u, 10u), bc6Run(35u, 1u, 0u, 4u),
    bc6Run(39u, 0u, 15u, 1u), bc6Run(40u, 0u, 14u, 1u), bc6Run(41u, 0u, 13u, 1u), bc6Run(42u, 0u, 12u, 1u),
    bc6Run(43u, 0u, 11u, 1u), bc6Run(44u, 0u, 10u, 1u), bc6Run(45u, 5u, 0u, 4u), bc6Run(49u, 4u, 15u, 1u),
    bc6Run(50u, 4u, 14u, 1u), bc6Run(51u, 4u, 13u, 1u), bc6Run(52u, 4u, 12u, 1u), bc6Run(53u, 4u, 11u, 1u),
    bc6Run(54u, 4u, 10u, 1u), bc6Run(55u, 9u, 0u, 4u), bc6Run(59u, 8u, 15u, 1u), bc6Run(60u, 8u, 14u, 1u),
    bc6Run(61u, 8u, 13u, 1u), bc6Run(62u, 8u, 12u, 1u), bc6Run(63u, 8u, 11u, 1u), bc6Run(64u, 8u, 10u, 1u),
    0u, 0u, 0u, 0u,
    0u, 0u, 0u, 0u,
    0u, 0u, 0u, 0u,
    0u, 0u, 0u, 0u,
    0u, 0u, 0u, 0u,
    0u, 0u, 0u, 0u,
  };

  // Subset of each texel and the anchor texels of subsets 1 and 2, per partition;
  // from bcdec by Sergii Kudlai (Unlicense), https://github.com/iOrange/bcdec
  inline constexpr std::array<uint32_t, 64> Bc7Partitions2 = {
    0xccccu, 0x8888u, 0xeeeeu, 0xecc8u, 0xc880u, 0xfeecu, 0xfec8u, 0xec80u,
    0xc800u, 0xffecu, 0xfe80u, 0xe800u, 0xffe8u, 0xff00u, 0xfff0u, 0xf000u,
    0xf710u, 0x008eu, 0x7100u, 0x08ceu, 0x008cu, 0x7310u, 0x3100u, 0x8cceu,
    0x088cu, 0x3110u, 0x6666u, 0x366cu, 0x17e8u, 0x0ff0u, 0x718eu, 0x399cu,
    0xaaaau, 0xf0f0u, 0x5a5au, 0x33ccu, 0x3c3cu, 0x55aau, 0x9696u, 0xa55au,
    0x73ceu, 0x13c8u, 0x324cu, 0x3bdcu, 0x6996u, 0xc33cu, 0x9966u, 0x0660u,
    0x0272u, 0x04e4u, 0x4e40u, 0x2720u, 0xc936u, 0x936cu, 0x39c6u, 0x639cu,
    0x9336u, 0x9cc6u, 0x817eu, 0xe718u, 0xccf0u, 0x0fccu, 0x7744u, 0xee22u,
  };
  inline constexpr std::array<uint32_t, 64> Bc7Partitions3 = {
    0xaa685050u, 0x6a5a5040u, 0x5a5a4200u, 0x5450a0a8u, 0xa5a50000u, 0xa0a05050u, 0x5555a0a0u, 0x5a5a5050u,
    0xaa550000u, 0xaa555500u, 0xaaaa5500u, 0x90909090u, 0x94949494u, 0xa4a4a4a4u, 0xa9a59450u, 0x2a0a4250u,
    0xa5945040u, 0x0a425054u, 0xa5a5a500u, 0x55a0a0a0u, 0xa8a85454u, 0x6a6a4040u, 0xa4a45000u, 0x1a1a0500u,
    0x0050a4a4u, 0xaaa59090u, 0x14696914u, 0x69691400u, 0xa08585a0u, 0xaa821414u, 0x50a4a450u, 0x6a5a0200u,
    0xa9a58000u, 0x5090a0a8u, 0xa8a09050u, 0x24242424u, 0x00aa5500u, 0x24924924u, 0x24499224u, 0x50a50a50u,
    0x500aa550u, 0xaaaa4444u, 0x66660000u, 0xa5a0a5a0u, 0x50a050a0u, 0x69286928u, 0x44aaaa44u, 0x66666600u,
    0xaa444444u, 0x54a854a8u, 0x95809580u, 0x96969600u, 0xa85454a8u, 0x80959580u, 0xaa141414u, 0x96960000u,
    0xaaaa1414u, 0xa05050a0u, 0xa0a5a5a0u, 0x96000000u, 0x40804080u, 0xa9a8a9a8u, 0xaaaaaa44u, 0x2a4a5254u,
  };
  inline constexpr std::array<uint32_t, 64> Bc7Anchors2 = {
    15u, 15u, 15u, 15u, 15u, 15u, 15u, 15u,
    15u, 15u, 15u, 15u, 15u, 15u, 15u, 15u,
    15u, 2u, 8u, 2u, 2u, 8u, 8u, 15u,
    2u, 8u, 2u, 2u, 8u, 8u, 2u, 2u,
    15u, 15u, 6u, 8u, 2u, 8u, 15u, 15u,
    2u, 8u, 2u, 2u, 2u, 15u, 15u, 6u,
    6u, 2u, 6u, 8u, 15u, 15u, 2u, 2u,
    15u, 15u, 15u, 15u, 15u, 2u, 2u, 15u,
  };
  inline constexpr std::array<uint32_t, 64> Bc7Anchors3a = {
    3u, 3u, 15u, 15u, 8u, 3u, 15u, 15u,
    8u, 8u, 6u, 6u, 6u, 5u, 3u, 3u,
    3u, 3u, 8u, 15u, 3u, 3u, 6u, 10u,
    5u, 8u, 8u, 6u, 8u, 5u, 15u, 15u,
    8u, 15u, 3u, 5u, 6u, 10u, 8u, 15u,
    15u, 3u, 15u, 5u, 15u, 15u, 15u, 15u,
    3u, 15u, 5u, 5u, 5u, 8u, 5u, 10u,
    5u, 10u, 8u, 13u, 15u, 12u, 3u, 3u,
  };
  inline constexpr std::array<uint32_t, 64> Bc7Anchors3b = {
    15u, 8u, 8u, 3u, 15u, 15u, 3u, 8u,
    15u, 15u, 15u, 15u, 15u, 15u, 15u, 8u,
    15u, 8u, 15u, 3u, 15u, 8u, 15u, 8u,
    3u, 15u, 6u, 10u, 15u, 15u, 10u, 8u,
    15u, 3u, 15u, 10u, 10u, 8u, 9u, 10u,
    6u, 15u, 8u, 15u, 3u, 6u, 6u, 8u,
    15u, 3u, 15u, 15u, 15u, 15u, 15u, 15u,
    15u, 15u, 15u, 15u, 3u, 15u, 15u, 8u,
  };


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

      case VK_FORMAT_BC6H_UFLOAT_BLOCK:
      case VK_FORMAT_BC6H_SFLOAT_BLOCK:
        return decodeBc6(block, index, format == VK_FORMAT_BC6H_SFLOAT_BLOCK);

      case VK_FORMAT_BC7_UNORM_BLOCK:
      case VK_FORMAT_BC7_SRGB_BLOCK:
        return decodeBc7(block, index);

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


  DxvkBcBlockLayout DxvkBcDecoder::getBc7Layout(ir::SsaDef block) {
    std::array<ir::SsaDef, 4u> words = { };

    for (uint32_t i = 0u; i < words.size(); i++)
      words[i] = component(block, i);

    Bc7Header header = parseBc7Header(words);

    ir::SsaDef subsets = m_builder.add(ir::Op::UBitExtract(ir::ScalarType::eU32, header.info, u32(0u), u32(2u)));

    DxvkBcBlockLayout result = { };
    result.hasPartition = m_builder.add(ir::Op::IEq(ir::ScalarType::eBool, subsets, u32(2u)));
    result.partition = header.partition;
    result.plane = m_builder.add(ir::Op::IAnd(ir::ScalarType::eU32,
      m_builder.add(ir::Op::ISub(ir::ScalarType::eU32, header.rotation, u32(1u))), u32(3u)));
    return result;
  }


  uint32_t DxvkBcDecoder::getPartitionMask(uint32_t partition) {
    return Bc7Partitions2.at(partition);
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


  ir::SsaDef DxvkBcDecoder::decodeBc6(ir::SsaDef block, ir::SsaDef index, bool isSigned) {
    std::array<ir::SsaDef, 4u> words = { };

    for (uint32_t i = 0u; i < words.size(); i++)
      words[i] = component(block, i);

    // Signed values travel in 32-bit integers with signed operations where it matters
    auto add = [&] (ir::SsaDef a, ir::SsaDef b) { return m_builder.add(ir::Op::IAdd(ir::ScalarType::eU32, a, b)); };
    auto sub = [&] (ir::SsaDef a, ir::SsaDef b) { return m_builder.add(ir::Op::ISub(ir::ScalarType::eU32, a, b)); };
    auto mul = [&] (ir::SsaDef a, ir::SsaDef b) { return m_builder.add(ir::Op::IMul(ir::ScalarType::eU32, a, b)); };
    auto shl = [&] (ir::SsaDef a, ir::SsaDef b) { return m_builder.add(ir::Op::IShl(ir::ScalarType::eU32, a, b)); };
    auto sshr = [&] (ir::SsaDef a, ir::SsaDef b) { return m_builder.add(ir::Op::SShr(ir::ScalarType::eU32, a, b)); };
    auto band = [&] (ir::SsaDef a, ir::SsaDef b) { return m_builder.add(ir::Op::IAnd(ir::ScalarType::eU32, a, b)); };
    auto bor = [&] (ir::SsaDef a, ir::SsaDef b) { return m_builder.add(ir::Op::IOr(ir::ScalarType::eU32, a, b)); };
    auto eq = [&] (ir::SsaDef a, ir::SsaDef b) { return m_builder.add(ir::Op::IEq(ir::ScalarType::eBool, a, b)); };
    auto ult = [&] (ir::SsaDef a, ir::SsaDef b) { return m_builder.add(ir::Op::ULt(ir::ScalarType::eBool, a, b)); };
    auto slt = [&] (ir::SsaDef a, ir::SsaDef b) { return m_builder.add(ir::Op::SLt(ir::ScalarType::eBool, a, b)); };
    auto either = [&] (ir::SsaDef a, ir::SsaDef b) { return m_builder.add(ir::Op::BOr(ir::ScalarType::eBool, a, b)); };
    auto both = [&] (ir::SsaDef a, ir::SsaDef b) { return m_builder.add(ir::Op::BAnd(ir::ScalarType::eBool, a, b)); };
    auto pick = [&] (ir::SsaDef c, ir::SsaDef a, ir::SsaDef b) { return m_builder.add(ir::Op::Select(ir::ScalarType::eU32, c, a, b)); };
    auto toU32 = [&] (ir::SsaDef c) { return pick(c, u32(1u), u32(0u)); };
    auto bits = [&] (ir::SsaDef offset, ir::SsaDef count) { return extractBits(words.data(), words.size(), offset, count); };
    auto extract = [&] (ir::SsaDef value, uint32_t offset, uint32_t count) {
      return m_builder.add(ir::Op::UBitExtract(ir::ScalarType::eU32, value, u32(offset), u32(count)));
    };
    auto extend = [&] (ir::SsaDef value, ir::SsaDef count) {
      return m_builder.add(ir::Op::SBitExtract(ir::ScalarType::eU32, value, u32(0u), count));
    };

    // Two mode bits, or five when the first two are 1x
    ir::SsaDef lowBits = band(words[0u], u32(3u));
    ir::SsaDef modeValue = pick(ult(lowBits, u32(2u)), lowBits, band(words[0u], u32(31u)));
    ir::SsaDef mode = lookup(Bc6ModeIndex, modeValue);
    ir::SsaDef info = lookup(Bc6Modes, mode);

    ir::SsaDef baseBits = extract(info, 0u, 5u);
    std::array<ir::SsaDef, 3u> deltaBits = { extract(info, 5u, 4u), extract(info, 9u, 4u), extract(info, 13u, 4u) };
    ir::SsaDef twoRegions = eq(extract(info, 17u, 1u), u32(1u));
    ir::SsaDef transform = eq(extract(info, 18u, 1u), u32(1u));
    ir::SsaDef headerBits = extract(info, 19u, 7u);

    // Gather the scattered header bits into the endpoint fields and the partition
    std::array<ir::SsaDef, 13u> fields = { };
    fields.fill(u32(0u));

    ir::SsaDef runBase = mul(mode, u32(Bc6RunsPerMode));

    for (uint32_t i = 0u; i < Bc6RunsPerMode; i++) {
      ir::SsaDef run = lookup(Bc6Runs, add(runBase, u32(i)));
      ir::SsaDef value = shl(bits(extract(run, 0u, 7u), extract(run, 15u, 5u)), extract(run, 11u, 4u));
      ir::SsaDef field = extract(run, 7u, 4u);

      for (uint32_t f = 0u; f < fields.size(); f++)
        fields[f] = bor(fields[f], pick(eq(field, u32(f)), value, u32(0u)));
    }

    ir::SsaDef partition = fields[12u];
    ir::SsaDef subset = pick(twoRegions,
      m_builder.add(ir::Op::UBitExtract(ir::ScalarType::eU32, lookup(Bc7Partitions2, partition), index, u32(1u))),
      u32(0u));
    ir::SsaDef anchor = lookup(Bc7Anchors2, partition);

    // Index bits follow the header; the anchor texels have one bit less
    ir::SsaDef indexBits = pick(twoRegions, u32(3u), u32(4u));
    ir::SsaDef firstTexel = eq(index, u32(0u));
    ir::SsaDef anchorsBefore = add(toU32(ult(u32(0u), index)), toU32(both(twoRegions, ult(anchor, index))));
    ir::SsaDef isAnchor = either(firstTexel, both(twoRegions, eq(index, anchor)));
    ir::SsaDef code = bits(sub(add(headerBits, mul(index, indexBits)), anchorsBefore), sub(indexBits, toU32(isAnchor)));
    ir::SsaDef weight = lookup(Bc7Weights, add(sub(shl(u32(1u), indexBits), u32(4u)), code));

    ir::SsaDef subsetTwo = eq(subset, u32(1u));
    ir::SsaDef baseMask = sub(shl(u32(1u), baseBits), u32(1u));
    ir::SsaDef extendDeltas = isSigned ? m_builder.makeConstant(true) : transform;

    auto unquantize = [&] (ir::SsaDef value) {
      if (!isSigned) {
        ir::SsaDef scaled = m_builder.add(ir::Op::UShr(ir::ScalarType::eU32,
          add(shl(value, u32(16u)), u32(0x8000u)), baseBits));
        scaled = pick(eq(value, baseMask), u32(0xffffu), scaled);
        scaled = pick(eq(value, u32(0u)), u32(0u), scaled);
        return pick(ult(u32(14u), baseBits), value, scaled);
      }

      ir::SsaDef negative = slt(value, u32(0u));
      ir::SsaDef magnitude = m_builder.add(ir::Op::IAbs(ir::ScalarType::eU32, value));
      ir::SsaDef topBits = sub(baseBits, u32(1u));
      ir::SsaDef scaled = sshr(add(shl(magnitude, u32(15u)), u32(0x4000u)), topBits);
      scaled = pick(ult(magnitude, sub(shl(u32(1u), topBits), u32(1u))), scaled, u32(0x7fffu));
      scaled = pick(eq(magnitude, u32(0u)), u32(0u), scaled);
      scaled = pick(negative, m_builder.add(ir::Op::INeg(ir::ScalarType::eU32, scaled)), scaled);
      return pick(ult(u32(15u), baseBits), value, scaled);
    };

    std::array<ir::SsaDef, 3u> channels = { };

    for (uint32_t c = 0u; c < 3u; c++) {
      ir::SsaDef base = fields[4u * c];
      base = isSigned ? extend(base, baseBits) : base;

      // Endpoints other than the base are deltas from it in transformed modes
      auto resolve = [&] (ir::SsaDef value) {
        value = pick(extendDeltas, extend(value, deltaBits[c]), value);
        ir::SsaDef sum = band(add(value, base), baseMask);
        sum = isSigned ? extend(sum, baseBits) : sum;
        return pick(transform, sum, value);
      };

      ir::SsaDef e0 = pick(subsetTwo, resolve(fields[4u * c + 2u]), base);
      ir::SsaDef e1 = resolve(pick(subsetTwo, fields[4u * c + 3u], fields[4u * c + 1u]));

      ir::SsaDef value = sshr(add(add(mul(unquantize(e0), sub(u32(64u), weight)),
        mul(unquantize(e1), weight)), u32(32u)), u32(6u));

      // Scale to the half-float range, then reinterpret as a half float
      ir::SsaDef half;

      if (isSigned) {
        ir::SsaDef negative = slt(value, u32(0u));
        ir::SsaDef magnitude = sshr(mul(m_builder.add(ir::Op::IAbs(ir::ScalarType::eU32, value)), u32(31u)), u32(5u));
        half = bor(magnitude, pick(both(negative, ult(u32(0u), magnitude)), u32(0x8000u), u32(0u)));
      } else {
        half = m_builder.add(ir::Op::UShr(ir::ScalarType::eU32, mul(value, u32(31u)), u32(6u)));
      }

      ir::SsaDef pair = m_builder.add(ir::Op::ConvertPackedF16toF32(ir::BasicType(ir::ScalarType::eF32, 2u), half));
      channels[c] = m_helper.emitExtractVector(m_builder, pair, 0u, 1u);
    }

    // Reserved modes decode to zero
    ir::SsaDef reserved = eq(mode, u32(14u));
    ir::BasicType vec4(ir::ScalarType::eF32, 4u);

    for (auto& channel : channels)
      channel = m_builder.add(ir::Op::Select(ir::ScalarType::eF32, reserved, f32(0.0f), channel));

    return m_builder.add(ir::Op::CompositeConstruct(vec4, channels[0u], channels[1u], channels[2u], f32(1.0f)));
  }


  DxvkBcDecoder::Bc7Header DxvkBcDecoder::parseBc7Header(const std::array<ir::SsaDef, 4u>& words) {
    auto add = [&] (ir::SsaDef a, ir::SsaDef b) { return m_builder.add(ir::Op::IAdd(ir::ScalarType::eU32, a, b)); };

    Bc7Header result = { };

    // The mode is the number of zero bits before the first set bit
    result.mode = m_builder.add(ir::Op::IFindLsb(ir::ScalarType::eU32,
      m_builder.add(ir::Op::IOr(ir::ScalarType::eU32,
        m_builder.add(ir::Op::IAnd(ir::ScalarType::eU32, words[0u], u32(0xffu))), u32(0x100u)))));
    result.info = lookup(Bc7Modes, result.mode);

    ir::SsaDef partitionBits = m_builder.add(ir::Op::UBitExtract(ir::ScalarType::eU32, result.info, u32(2u), u32(3u)));
    ir::SsaDef rotationBits = m_builder.add(ir::Op::UBitExtract(ir::ScalarType::eU32, result.info, u32(5u), u32(2u)));

    result.offset = add(result.mode, u32(1u));
    result.partition = extractBits(words.data(), words.size(), result.offset, partitionBits);
    result.offset = add(result.offset, partitionBits);
    result.rotation = extractBits(words.data(), words.size(), result.offset, rotationBits);
    result.offset = add(result.offset, rotationBits);
    return result;
  }


  ir::SsaDef DxvkBcDecoder::decodeBc7(ir::SsaDef block, ir::SsaDef index) {
    std::array<ir::SsaDef, 4u> words = { };

    for (uint32_t i = 0u; i < words.size(); i++)
      words[i] = component(block, i);

    auto add = [&] (ir::SsaDef a, ir::SsaDef b) { return m_builder.add(ir::Op::IAdd(ir::ScalarType::eU32, a, b)); };
    auto sub = [&] (ir::SsaDef a, ir::SsaDef b) { return m_builder.add(ir::Op::ISub(ir::ScalarType::eU32, a, b)); };
    auto mul = [&] (ir::SsaDef a, ir::SsaDef b) { return m_builder.add(ir::Op::IMul(ir::ScalarType::eU32, a, b)); };
    auto eq = [&] (ir::SsaDef a, ir::SsaDef b) { return m_builder.add(ir::Op::IEq(ir::ScalarType::eBool, a, b)); };
    auto lt = [&] (ir::SsaDef a, ir::SsaDef b) { return m_builder.add(ir::Op::ULt(ir::ScalarType::eBool, a, b)); };
    auto both = [&] (ir::SsaDef a, ir::SsaDef b) { return m_builder.add(ir::Op::BAnd(ir::ScalarType::eBool, a, b)); };
    auto either = [&] (ir::SsaDef a, ir::SsaDef b) { return m_builder.add(ir::Op::BOr(ir::ScalarType::eBool, a, b)); };
    auto pick = [&] (ir::SsaDef c, ir::SsaDef a, ir::SsaDef b) { return m_builder.add(ir::Op::Select(ir::ScalarType::eU32, c, a, b)); };
    auto toU32 = [&] (ir::SsaDef c) { return pick(c, u32(1u), u32(0u)); };
    auto bits = [&] (ir::SsaDef offset, ir::SsaDef count) { return extractBits(words.data(), words.size(), offset, count); };

    Bc7Header header = parseBc7Header(words);
    ir::SsaDef mode = header.mode;

    auto field = [&] (uint32_t offset, uint32_t count) {
      return m_builder.add(ir::Op::UBitExtract(ir::ScalarType::eU32, header.info, u32(offset), u32(count)));
    };

    ir::SsaDef ns = field(0u, 2u);
    ir::SsaDef isb = field(7u, 1u);
    ir::SsaDef cb = field(8u, 4u);
    ir::SsaDef ab = field(12u, 4u);
    ir::SsaDef epb = field(16u, 1u);
    ir::SsaDef spb = field(17u, 1u);
    ir::SsaDef ib = field(18u, 3u);
    ir::SsaDef ib2 = field(21u, 2u);

    ir::SsaDef partition = header.partition;
    ir::SsaDef rotation = header.rotation;
    ir::SsaDef indexSelect = bits(header.offset, isb);

    ir::SsaDef colorBase = add(header.offset, isb);
    ir::SsaDef endpointCount = mul(ns, u32(2u));
    ir::SsaDef alphaBase = add(colorBase, mul(mul(endpointCount, cb), u32(3u)));
    ir::SsaDef pBase = add(alphaBase, mul(endpointCount, ab));
    ir::SsaDef indexBase = add(pBase, add(mul(endpointCount, epb), mul(ns, spb)));

    // Subset of this texel and the anchor texels, whose index has one bit less
    ir::SsaDef twoSubsets = eq(ns, u32(2u));
    ir::SsaDef threeSubsets = eq(ns, u32(3u));

    ir::SsaDef subset = pick(twoSubsets,
      m_builder.add(ir::Op::UBitExtract(ir::ScalarType::eU32, lookup(Bc7Partitions2, partition), index, u32(1u))),
      pick(threeSubsets,
        m_builder.add(ir::Op::UBitExtract(ir::ScalarType::eU32, lookup(Bc7Partitions3, partition), mul(index, u32(2u)), u32(2u))),
        u32(0u)));

    ir::SsaDef anchor1 = pick(threeSubsets, lookup(Bc7Anchors3a, partition), lookup(Bc7Anchors2, partition));
    ir::SsaDef anchor2 = lookup(Bc7Anchors3b, partition);

    ir::SsaDef hasAnchor1 = either(twoSubsets, threeSubsets);
    ir::SsaDef firstTexel = eq(index, u32(0u));

    ir::SsaDef anchorsBefore = add(toU32(lt(u32(0u), index)), add(
      toU32(both(hasAnchor1, lt(anchor1, index))),
      toU32(both(threeSubsets, lt(anchor2, index)))));
    ir::SsaDef isAnchor = either(firstTexel, either(
      both(hasAnchor1, eq(index, anchor1)),
      both(threeSubsets, eq(index, anchor2))));

    ir::SsaDef index1 = bits(sub(add(indexBase, mul(index, ib)), anchorsBefore), sub(ib, toU32(isAnchor)));

    ir::SsaDef hasIndex2 = lt(u32(0u), ib2);
    ir::SsaDef index2Base = sub(add(indexBase, mul(ib, u32(16u))), ns);
    ir::SsaDef index2 = bits(
      sub(add(index2Base, mul(index, ib2)), toU32(lt(u32(0u), index))),
      pick(hasIndex2, sub(ib2, toU32(firstTexel)), u32(0u)));

    // Index selection swaps which index set weights the color and the alpha
    ir::SsaDef swapIndices = both(hasIndex2, eq(indexSelect, u32(1u)));
    ir::SsaDef colorIndex = pick(swapIndices, index2, index1);
    ir::SsaDef colorBits = pick(swapIndices, ib2, ib);
    ir::SsaDef alphaIndex = pick(hasIndex2, pick(swapIndices, index1, index2), index1);
    ir::SsaDef alphaBits = pick(hasIndex2, pick(swapIndices, ib, ib2), ib);

    auto weight = [&] (ir::SsaDef idx, ir::SsaDef count) {
      ir::SsaDef base = sub(m_builder.add(ir::Op::IShl(ir::ScalarType::eU32, u32(1u), count)), u32(4u));
      return lookup(Bc7Weights, add(base, idx));
    };

    ir::SsaDef colorWeight = weight(colorIndex, colorBits);
    ir::SsaDef alphaWeight = weight(alphaIndex, alphaBits);

    // P-bits extend every channel of an endpoint, per endpoint or shared by a subset
    ir::SsaDef pCount = add(epb, spb);
    ir::SsaDef pIndex0 = pick(eq(epb, u32(1u)), mul(subset, u32(2u)), subset);
    ir::SsaDef pIndex1 = pick(eq(epb, u32(1u)), add(mul(subset, u32(2u)), u32(1u)), subset);
    std::array<ir::SsaDef, 2u> pBits = {
      bits(add(pBase, pIndex0), pCount),
      bits(add(pBase, pIndex1), pCount),
    };

    auto expand = [&] (ir::SsaDef value, ir::SsaDef p, ir::SsaDef count) {
      ir::SsaDef v = m_builder.add(ir::Op::IOr(ir::ScalarType::eU32,
        m_builder.add(ir::Op::IShl(ir::ScalarType::eU32, value, pCount)), p));
      ir::SsaDef n = add(count, pCount);
      ir::SsaDef hiBits = m_builder.add(ir::Op::IShl(ir::ScalarType::eU32, v, sub(u32(8u), m_builder.add(ir::Op::UMin(ir::ScalarType::eU32, n, u32(8u))))));
      ir::SsaDef loBits = m_builder.add(ir::Op::UShr(ir::ScalarType::eU32, v,
        sub(m_builder.add(ir::Op::UMax(ir::ScalarType::eU32, mul(n, u32(2u)), u32(8u))), u32(8u))));
      return m_builder.add(ir::Op::IOr(ir::ScalarType::eU32, hiBits, loBits));
    };

    auto interpolate = [&] (ir::SsaDef e0, ir::SsaDef e1, ir::SsaDef w) {
      ir::SsaDef sum = add(add(mul(sub(u32(64u), w), e0), mul(w, e1)), u32(32u));
      return m_builder.add(ir::Op::UShr(ir::ScalarType::eU32, sum, u32(6u)));
    };

    ir::SsaDef endpoint0 = mul(subset, u32(2u));
    std::array<ir::SsaDef, 4u> channels = { };

    for (uint32_t c = 0u; c < 4u; c++) {
      std::array<ir::SsaDef, 2u> e = { };

      for (uint32_t i = 0u; i < 2u; i++) {
        ir::SsaDef endpoint = add(endpoint0, u32(i));

        ir::SsaDef offset = c < 3u
          ? add(colorBase, mul(add(mul(endpointCount, u32(c)), endpoint), cb))
          : add(alphaBase, mul(endpoint, ab));

        e[i] = expand(bits(offset, c < 3u ? cb : ab), pBits[i], c < 3u ? cb : ab);
      }

      channels[c] = interpolate(e[0u], e[1u], c < 3u ? colorWeight : alphaWeight);
    }

    channels[3u] = pick(eq(ab, u32(0u)), u32(255u), channels[3u]);

    // Rotation swaps alpha with one color channel
    std::array<ir::SsaDef, 4u> rotated = channels;

    for (uint32_t c = 0u; c < 3u; c++) {
      ir::SsaDef swap = eq(rotation, u32(c + 1u));
      rotated[c] = pick(swap, channels[3u], channels[c]);
      rotated[3u] = pick(swap, channels[c], rotated[3u]);
    }

    // A block without a mode bit decodes to zero
    ir::SsaDef invalid = eq(mode, u32(8u));
    std::array<ir::SsaDef, 4u> values = { };

    for (uint32_t c = 0u; c < 4u; c++) {
      ir::SsaDef value = m_builder.add(ir::Op::ConvertItoF(ir::ScalarType::eF32, pick(invalid, u32(0u), rotated[c])));
      values[c] = m_builder.add(ir::Op::FMul(ir::ScalarType::eF32, value, f32(1.0f / 255.0f)));
    }

    return m_builder.add(ir::Op::CompositeConstruct(ir::BasicType(ir::ScalarType::eF32, 4u),
      values[0u], values[1u], values[2u], values[3u]));
  }


  ir::SsaDef DxvkBcDecoder::extractBits64(ir::SsaDef lo, ir::SsaDef hi, ir::SsaDef offset, uint32_t count) {
    std::array<ir::SsaDef, 2u> words = { lo, hi };
    return extractBits(words.data(), words.size(), offset, u32(count));
  }


  ir::SsaDef DxvkBcDecoder::extractBits(const ir::SsaDef* words, uint32_t wordCount, ir::SsaDef offset, ir::SsaDef count) {
    // Bits may straddle two words; shift amounts stay below 32
    ir::SsaDef wordIndex = m_builder.add(ir::Op::UShr(ir::ScalarType::eU32, offset, u32(5u)));
    ir::SsaDef shift = m_builder.add(ir::Op::IAnd(ir::ScalarType::eU32, offset, u32(31u)));

    ir::SsaDef lo = words[0u];
    ir::SsaDef hi = u32(0u);

    for (uint32_t i = 0u; i < wordCount; i++) {
      ir::SsaDef isWord = m_builder.add(ir::Op::IEq(ir::ScalarType::eBool, wordIndex, u32(i)));

      if (i)
        lo = m_builder.add(ir::Op::Select(ir::ScalarType::eU32, isWord, words[i], lo));

      if (i + 1u < wordCount)
        hi = m_builder.add(ir::Op::Select(ir::ScalarType::eU32, isWord, words[i + 1u], hi));
    }

    ir::SsaDef carryShift = m_builder.add(ir::Op::UMin(ir::ScalarType::eU32,
      m_builder.add(ir::Op::ISub(ir::ScalarType::eU32, u32(32u), shift)), u32(31u)));
    ir::SsaDef carry = m_builder.add(ir::Op::IShl(ir::ScalarType::eU32, hi, carryShift));
    carry = m_builder.add(ir::Op::Select(ir::ScalarType::eU32,
      m_builder.add(ir::Op::IEq(ir::ScalarType::eBool, shift, u32(0u))), u32(0u), carry));

    ir::SsaDef value = m_builder.add(ir::Op::IOr(ir::ScalarType::eU32,
      m_builder.add(ir::Op::UShr(ir::ScalarType::eU32, lo, shift)), carry));
    ir::SsaDef mask = m_builder.add(ir::Op::ISub(ir::ScalarType::eU32,
      m_builder.add(ir::Op::IShl(ir::ScalarType::eU32, u32(1u), count)), u32(1u)));
    return m_builder.add(ir::Op::IAnd(ir::ScalarType::eU32, value, mask));
  }


  template<size_t N>
  ir::SsaDef DxvkBcDecoder::lookup(const std::array<uint32_t, N>& table, ir::SsaDef index) {
    auto& def = m_tables[table.data()];

    if (!def) {
      ir::Op constant(ir::OpCode::eConstant, ir::Type(ir::ScalarType::eU32).addArrayDimension(N));

      for (uint32_t value : table)
        constant.addOperand(value);

      def = m_builder.add(std::move(constant));
    }

    return m_builder.add(ir::Op::ConstantLoad(ir::ScalarType::eU32, def, index));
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
