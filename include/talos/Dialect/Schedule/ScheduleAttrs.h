#ifndef TALOS_DIALECT_SCHEDULE_ATTRS_H
#define TALOS_DIALECT_SCHEDULE_ATTRS_H
#include "mlir/IR/BuiltinAttributes.h"
#include "talos/Dialect/Schedule/ScheduleEnums.h"
#include "talos/Interfaces/ScheduleAttrInterfaces.h"
#define GET_ATTRDEF_CLASSES
#include "talos/Dialect/Schedule/ScheduleAttrs.h.inc"

namespace talos::schedule {

template <typename OpT> inline ComputeGraphAttr getComputeGraph(OpT op) {
  return ::llvm::cast_or_null<ComputeGraphAttr>(op.getComputeGraphAttr());
}

template <typename OpT>
inline ContinuationSiteAttr getContinuationSite(OpT op) {
  return ::llvm::cast_or_null<ContinuationSiteAttr>(op.getSiteAttr());
}

template <typename OpT> inline TimingSiteAttr getTimingSite(OpT op) {
  return ::llvm::cast_or_null<TimingSiteAttr>(op.getTimingAttr());
}

template <typename OpT> inline NBASiteAttr getNBASite(OpT op) {
  return ::llvm::cast_or_null<NBASiteAttr>(op.getSiteAttr());
}

template <typename OpT> inline EventSiteAttr getEventSite(OpT op) {
  return ::llvm::cast_or_null<EventSiteAttr>(op.getSiteAttr());
}

template <typename OpT> inline FragmentABIAttr getFragmentAbi(OpT op) {
  return ::llvm::cast_or_null<FragmentABIAttr>(op.getFragmentAbiAttr());
}

} // namespace talos::schedule
#endif
