//===- SDFState.h - Timing visible to the simulator and VPI ----*- C++ -*-===//

#ifndef TALOS_RUNTIME_LIB_SDFSTATE_H
#define TALOS_RUNTIME_LIB_SDFSTATE_H

#include "talos/Runtime/SDFAnnotator.h"

#include <memory>

/// One set of path times and specparams at one min:typ:max corner.
struct SDFCorner {
  explicit SDFCorner(talos::sdf::Table decoded)
      : table(std::move(decoded)), index(table) {}

  talos::sdf::Table table;
  talos::sdf::AnnotationIndex index;
  talos::sdf::AnnotationState committed;
};

/// Each simulation owns its decoded table. Only a design with VPI path
/// reflection has additional corners (38.10).
struct SDFState : SDFCorner {
  explicit SDFState(talos::sdf::Table decoded);
  talos::sdf::LoadIndex loads;
  /// Active primitive delays in simulation ticks, by inertial driver.
  std::unordered_map<uint64_t, std::array<uint64_t, 3>> gates;
  std::unordered_map<uint64_t, uint32_t> gateByObject;
  std::array<std::unique_ptr<SDFCorner>, 3> alternatives;

  // Always compare the contents. A file can change between calls (32.6).
  std::string contents;
  std::optional<talos::sdf::RecordFile> file;
};

#endif
