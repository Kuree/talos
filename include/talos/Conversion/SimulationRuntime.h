//===- SimulationRuntime.h - Shared simulation/runtime mappings -*- C++ -*-===//
//
// Target-independent mappings used by native and bytecode lowering.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_CONVERSION_SIMULATIONRUNTIME_H
#define TALOS_CONVERSION_SIMULATIONRUNTIME_H

#include "talos/Dialect/Schedule/EvalRoles.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/ScheduleMetadata.h"
#include "talos/Dialect/Simulation/SimulationAttrs.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Dialect/Simulation/SimulationTypes.h"
#include "talos/Runtime/Runtime.h"

#include "mlir/IR/Operation.h"

#include <cstdint>
#include <limits>

namespace talos {

/// Encoding of a MOS delay read directly from a signal (28.16).
inline uint32_t getMosDelayFlags(mlir::Type handle, bool isSigned,
                                 bool unitDelay) {
  auto net = mlir::dyn_cast<sim::NetType>(handle);
  mlir::Type type = net ? net.getElementType()
                        : mlir::cast<sim::RefType>(handle).getElementType();
  return (isSigned ? TALOS_RT_MOS_DELAY_SIGNED : 0) |
         (mlir::isa<mlir::FloatType>(type) ? TALOS_RT_MOS_DELAY_REAL : 0) |
         (unitDelay ? TALOS_RT_MOS_DELAY_UNIT : 0);
}

inline uint32_t getInertialDriverFlags(bool raw, bool deferResolution,
                                       bool vectorDelay) {
  uint32_t flags = 0;
  if (vectorDelay)
    flags |= TALOS_RT_INERTIAL_DRIVER_VECTOR_DELAY;
  if (deferResolution)
    flags |= TALOS_RT_INERTIAL_DRIVER_DEFER_RESOLUTION;
  if (raw)
    flags |= TALOS_RT_INERTIAL_DRIVER_PUBLISH_RAW;
  return flags;
}

inline uint32_t getContinuousLeafFlags(bool driver, bool raw,
                                       bool deferResolution) {
  return (driver ? TALOS_RT_CONTINUOUS_DRIVER : 0) |
         getInertialDriverFlags(raw, driver && (raw || deferResolution),
                                /*vectorDelay=*/false);
}

inline uint32_t getRuntimeEventRegion(sim::EventRegion region) {
  switch (region) {
  case sim::EventRegion::Active:
    return TALOS_RT_REGION_ACTIVE;
  case sim::EventRegion::Inactive:
    return TALOS_RT_REGION_INACTIVE;
  case sim::EventRegion::ReInactive:
    return TALOS_RT_REGION_RE_INACTIVE;
  case sim::EventRegion::Observed:
    return TALOS_RT_REGION_OBSERVED;
  case sim::EventRegion::Reactive:
    return TALOS_RT_REGION_REACTIVE;
  case sim::EventRegion::Postponed:
    return TALOS_RT_REGION_POSTPONED;
  default:
    return std::numeric_limits<uint32_t>::max();
  }
}

/// The flags of the wait record of a signal wait.
inline uint32_t getRuntimeSignalWaitFlags(mlir::Operation *operation) {
  namespace metadata = schedule::metadata;
  uint32_t flags = TALOS_RT_WAIT_FLAGS_NONE;
  if (schedule::has<metadata::ownUpdatesIgnoredWait>(operation))
    flags |= TALOS_RT_WAIT_SUPPRESS_OWN_UPDATES;
  // An event control has completed before its controlled body runs (9.4.2).
  // Repeating the enclosing always procedure does not keep that wait armed.
  if (schedule::has<metadata::topLevelWildcardWait>(operation) ||
      schedule::has<metadata::proceduralEventWait>(operation))
    flags |= TALOS_RT_WAIT_SUPPRESS_ACTIVE_SELF;
  if (schedule::has<metadata::takesClientChanges>(operation))
    flags |= TALOS_RT_WAIT_TAKE_CLIENT_CHANGES;
  if (schedule::has<metadata::stateOnlyWait>(operation))
    flags |= TALOS_RT_WAIT_STATE_ONLY;
  if (schedule::has<schedule::Field::ConditionWait>(operation))
    flags |= TALOS_RT_WAIT_CONDITION;
  if (sim::has<sim::metadata::ReportsManagedReads>(operation))
    flags |= TALOS_RT_WAIT_TAKE_READS;
  return flags;
}

inline uint32_t getRuntimeResumeActionFlags(mlir::Operation *operation) {
  auto region = operation->getAttrOfType<sim::EventRegionAttr>("resume_region");
  if (!region)
    return 0;
  if (region.getValue() == sim::EventRegion::Inactive &&
      schedule::hasEvalRoles(operation->getParentOp(),
                             schedule::EvalRole::ClockedKernel))
    return TALOS_RT_ACTION_RESUME_DEFERRED_CLOCK;
  if (region.getValue() == sim::EventRegion::PostObserved)
    return TALOS_RT_ACTION_RESUME_POST_OBSERVED;
  if (region.getValue() == sim::EventRegion::ObservedEnd)
    return TALOS_RT_ACTION_RESUME_OBSERVED_END;
  uint32_t ordinal = getRuntimeEventRegion(region.getValue());
  return ordinal == std::numeric_limits<uint32_t>::max()
             ? ordinal
             : TALOS_RT_ACTION_RESUME_REGION(ordinal);
}

} // namespace talos

#endif // TALOS_CONVERSION_SIMULATIONRUNTIME_H
