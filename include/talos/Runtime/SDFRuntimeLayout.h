//===- SDFRuntimeLayout.h - Runtime SDF annotation table -------*- C++ -*-===//

#ifndef TALOS_RUNTIME_SDFRUNTIMELAYOUT_H
#define TALOS_RUNTIME_SDFRUNTIMELAYOUT_H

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
  static constexpr uint64_t version = 6;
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
    uint64_t registration;
    std::string_view instance;
    std::string_view cellType;
    std::string_view input;
    std::string_view output;
    // A load of an interconnect (32.4.4) has no `input`, and lines of text in
    // two fields. A line has the relative path of an instance, a tab and a name.
    // `cellType` has a line for each instance around the load, with its cell
    // type. `guard` has the ports at the load's connection: `1` before the only
    // source, `+` before one of several, `^` before another load; or only `*`
    // for an actual without a net.
    // Path records carry the guard (PathCondition::sourceText) and the
    // invocation percentages used for omitted pulse limits (32.7).
    std::string_view guard;
    uint64_t rejectPercent = 100, errorPercent = 100;
    // The reject limits that SDF has set at startup, a bit for each transition,
    // then the error limits.
    uint64_t annotatedLimits = 0;
    // If a LABEL can change the authored delays or PATHPULSE$ limits: the time
    // unit and the expressions (SDFLabel.h), with an empty line after each.
    uint64_t unitFs = 0;
    std::string_view labelDelays;
    std::string_view labelPulse;
  };

  // After the paths comes 0 if the ports in the scope can't have interconnect
  // delays, because the file had none at compile time, and a text with the input and inout ports that can't have
  // an interconnect delay: lines with an instance path, a tab and a name. Then
  // the number of specparams and their records.
  struct Specparam {
    std::string_view instance;
    std::string_view cellType;
    std::string_view name;
    // The hierarchical name, as the expressions use it.
    std::string_view path;
    // The value at the start, and the initializer if it names specparams.
    std::string_view value;
    std::string_view expression;
    uint64_t unitFs = 0;
    uint64_t precisionFs = 0;
    // Whether the specparam also has a use that can't change later.
    uint64_t fixed = 0;
  };
};

} // namespace talos::sdf

#endif
