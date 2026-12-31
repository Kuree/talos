#ifndef TALOS_DIALECT_SCHEDULE_ENUMS_H
#define TALOS_DIALECT_SCHEDULE_ENUMS_H
#include "mlir/IR/BuiltinAttributes.h"
#include "mlir/Support/LogicalResult.h"
#include "talos/Dialect/Schedule/ScheduleEnums.h.inc"
#include "llvm/ADT/DenseMapInfo.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/Support/raw_ostream.h"
#include <cstdint>
#include <optional>
#include <string>
namespace talos::schedule {
inline constexpr bool isChangeTrigger(ComputeTriggerKind trigger) {
  return trigger == ComputeTriggerKind::Change ||
         trigger == ComputeTriggerKind::ChangeToBits;
}
} // namespace talos::schedule
#endif
