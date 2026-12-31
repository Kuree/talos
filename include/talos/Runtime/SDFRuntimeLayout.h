//===- SDFRuntimeLayout.h - Runtime SDF annotation table -------*- C++ -*-===//

#ifndef TALOS_RUNTIME_SDFRUNTIMELAYOUT_H
#define TALOS_RUNTIME_SDFRUNTIMELAYOUT_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace talos::sdf {

// A call carries a bounded table of the paths reachable from its annotation
// scope. Each record contains the fixed fields below, then length-prefixed
// text for instance path (relative to the call's root), cell type and ports.
// All integers are little endian. A table starts with the header fields.
struct RuntimeAnnotationTable {
  static constexpr uint64_t version = 4;
  static constexpr uint64_t maxTargets = 1 << 20;
  static constexpr uint64_t maxApplicationWork = 1 << 22;
  static constexpr uint64_t maxInputBytes = 64 * 1024 * 1024;

  struct Header {
    uint64_t version;
    uint64_t targetCount;
    uint64_t designPrecisionFs;
    uint64_t corner;
    uint64_t sourceCorner;
    // Length-prefixed scope and factor text follow the fixed header.
  };

  struct Path {
    static constexpr size_t transitionCount = 12;
    uint64_t precisionFs;
    uint64_t cellCount;
    std::array<uint64_t, transitionCount> cells;
    std::string_view instance;
    std::string_view cellType;
    std::string_view input;
    std::string_view output;
    // Variable path records also carry the authored condition and the
    // invocation percentages used for omitted pulse limits (32.7).
    std::string_view guard;
    uint64_t rejectPercent = 100, errorPercent = 100;
  };
};

} // namespace talos::sdf

#endif
