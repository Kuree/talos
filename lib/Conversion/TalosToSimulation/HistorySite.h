//===- HistorySite.h - Bind sampled names to history rings -----*- C++ -*-===//
#ifndef TALOS_LIB_CONVERSION_TALOSTOSIMULATION_HISTORYSITE_H
#define TALOS_LIB_CONVERSION_TALOSTOSIMULATION_HISTORYSITE_H
#include "UnitLoweringInputs.h"

namespace talos::simlowering {
inline void bindHistorySite(const UnitLoweringInputs &loweringInputs,
                            mlir::Operation *operand, mlir::Value value) {
  using namespace mlir;
  simlowering::UnitLoweringInputs::HistorySite *site = nullptr;
  if (!loweringInputs.histories.empty())
    for (Operation *op = operand; op; op = op->getParentOp()) {
      auto id = op->getAttrOfType<IntegerAttr>("node_id");
      auto found = loweringInputs.histories.find(id);
      if (found != loweringInputs.histories.end()) {
        site = found->second.get();
        break;
      }
    }
  if (!site)
    return;
  SmallVector<Operation *> created{value.getDefiningOp()};
  while (!created.empty()) {
    Operation *read = created.pop_back_val();
    if (auto ring = dyn_cast<sim::SimClockedSampleReadOp>(read)) {
      {
        std::lock_guard<std::mutex> lock(site->mutex);
        site->rings.push_back({ring.getId(), ring.getDepth(), ring.getAge(),
                               ring.getResult().getType()});
      }
    } else
      for (Value part : read->getOperands())
        if (Operation *definition = part.getDefiningOp())
          created.push_back(definition);
  }
}
} // namespace talos::simlowering
#endif
