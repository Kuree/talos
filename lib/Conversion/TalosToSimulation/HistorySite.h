//===- HistorySite.h - Bind sampled names to history rings -----*- C++ -*-===//
#ifndef TALOS_LIB_CONVERSION_TALOSTOSIMULATION_HISTORYSITE_H
#define TALOS_LIB_CONVERSION_TALOSTOSIMULATION_HISTORYSITE_H
#include "UnitLoweringInputs.h"

namespace talos::simlowering {
inline void bindHistorySite(const UnitLoweringInputs &loweringInputs,
                            mlir::Operation *operand, mlir::Value value) {
  simlowering::UnitLoweringInputs::HistorySite *site = nullptr;
  if (!loweringInputs.histories.empty())
    for (mlir::Operation *op = operand; op; op = op->getParentOp()) {
      auto id = op->getAttrOfType<mlir::IntegerAttr>("node_id");
      auto found = loweringInputs.histories.find(id);
      if (found != loweringInputs.histories.end()) {
        site = found->second.get();
        break;
      }
    }
  if (!site)
    return;
  llvm::SmallVector<mlir::Operation *> created{value.getDefiningOp()};
  while (!created.empty()) {
    mlir::Operation *read = created.pop_back_val();
    if (auto ring = mlir::dyn_cast<sim::SimClockedSampleReadOp>(read)) {
      {
        std::lock_guard<std::mutex> lock(site->mutex);
        site->rings.push_back({ring.getId(), ring.getDepth(), ring.getAge(),
                               ring.getResult().getType()});
      }
    } else
      for (mlir::Value part : read->getOperands())
        if (mlir::Operation *definition = part.getDefiningOp())
          created.push_back(definition);
  }
}
} // namespace talos::simlowering
#endif
