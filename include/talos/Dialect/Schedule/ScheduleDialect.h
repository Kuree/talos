#ifndef TALOS_DIALECT_SCHEDULE_DIALECT_H
#define TALOS_DIALECT_SCHEDULE_DIALECT_H
#include "mlir/IR/BuiltinAttributes.h"
#include "mlir/IR/Dialect.h"
#include "talos/Dialect/DiscardableAttributes.h"
#include "talos/Dialect/Schedule/ScheduleDialect.h.inc"
namespace talos::schedule {
using ProcessCheckpoint = ScheduleDialect::ProcessCheckpointAttrHelper;
} // namespace talos::schedule
#endif
