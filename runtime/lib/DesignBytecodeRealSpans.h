//===- DesignBytecodeRealSpans.h - Real fields in state stores ---*- C++
//-*-===//

#ifndef TALOS_RUNTIME_LIB_DESIGNBYTECODEREALSPANS_H
#define TALOS_RUNTIME_LIB_DESIGNBYTECODEREALSPANS_H

#include "DesignBytecodeImage.h"
#include "RuntimeInternal.h"

namespace talos::designbytecode {

// A store of an unpacked aggregate can name a table of real fields in
// the constant pool. The table is little-endian and need not be aligned.
inline bool decodeStoreRealSpans(const Image &image,
                                 const Instruction &instruction, uint64_t width,
                                 std::vector<talos_rt_real_span_v1> &spans) {
  uint64_t offset = instruction.immediate;
  uint32_t count = instruction.auxiliary;
  constexpr unsigned stride = 24;
  if (offset > image.constantSize ||
      count > (image.constantSize - offset) / stride)
    return false;
  const auto *entry = image.data + image.constants + offset;
  spans.reserve(count);
  for (uint32_t i = 0; i < count; ++i, entry += stride)
    spans.push_back({read64(entry), read64(entry + 8), read32(entry + 16),
                     read16(entry + 20), read16(entry + 22)});
  return validateRealSpans(spans.data(), count, width);
}

} // namespace talos::designbytecode

#endif
