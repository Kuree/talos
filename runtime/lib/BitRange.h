//===- BitRange.h - Copies and comparisons of plane bits --------*- C++ -*-===//

#ifndef TALOS_RUNTIME_LIB_BITRANGE_H
#define TALOS_RUNTIME_LIB_BITRANGE_H

#include <algorithm>
#include <cstdint>
#include <cstring>

namespace talos::runtime {

// Copy `width` bits from bit `sourceOffset` of `source` to bit
// `destinationOffset` of `destination`.
inline void copyBitRange(uint8_t *destination, uint64_t destinationOffset,
                         const uint8_t *source, uint64_t sourceOffset,
                         uint64_t width) {
  if (((destinationOffset | sourceOffset | width) & 7) == 0) {
    std::memcpy(destination + destinationOffset / 8, source + sourceOffset / 8,
                static_cast<size_t>(width / 8));
    return;
  }
  for (uint64_t bit = 0; bit != width; ++bit) {
    uint8_t sourceMask = static_cast<uint8_t>(1u << ((sourceOffset + bit) & 7));
    uint8_t destinationMask =
        static_cast<uint8_t>(1u << ((destinationOffset + bit) & 7));
    uint8_t &destinationByte = destination[(destinationOffset + bit) / 8];
    if (source[(sourceOffset + bit) / 8] & sourceMask)
      destinationByte |= destinationMask;
    else
      destinationByte &= static_cast<uint8_t>(~destinationMask);
  }
}

inline void clearBitRange(uint8_t *plane, uint64_t offset, uint64_t width) {
  if (((offset | width) & 7) == 0) {
    std::memset(plane + offset / 8, 0, static_cast<size_t>(width / 8));
    return;
  }
  for (uint64_t bit = offset; bit != offset + width; ++bit)
    plane[bit / 8] &= static_cast<uint8_t>(~(1u << (bit & 7)));
}

// Whether `width` bits at `offset` of `plane` differ from the first `width`
// bits of `replacement`, or from zeros without one.
inline bool bitRangeDiffers(const uint8_t *plane, uint64_t offset,
                            const uint8_t *replacement, uint64_t width) {
  if (((offset | width) & 7) == 0) {
    const uint8_t *current = plane + offset / 8;
    size_t bytes = static_cast<size_t>(width / 8);
    if (replacement)
      return std::memcmp(current, replacement, bytes) != 0;
    return std::any_of(current, current + bytes,
                       [](uint8_t byte) { return byte != 0; });
  }
  for (uint64_t bit = 0; bit != width; ++bit) {
    bool before = (plane[(offset + bit) / 8] >> ((offset + bit) & 7)) & 1;
    bool after = replacement && ((replacement[bit / 8] >> (bit & 7)) & 1);
    if (before != after)
      return true;
  }
  return false;
}

} // namespace talos::runtime

#endif // TALOS_RUNTIME_LIB_BITRANGE_H
