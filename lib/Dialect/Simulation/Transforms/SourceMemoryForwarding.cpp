//===- SourceMemoryForwarding.cpp - Forward source memory loads -----------===//

#include "talos/Dialect/Simulation/Transforms/SourceMemoryForwarding.h"
#include "talos/Analysis/SourceMemoryAnalysis.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/IR/Builders.h"
#include "mlir/IR/Dominance.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallVector.h"

using namespace mlir;

namespace talos::sim {

uint64_t
forwardSourceMemoryLoads(SimFuncOp function, bool canonicalWrites,
                         llvm::function_ref<bool(Operation *)> canForward,
                         const analysis::HandleDataflowAnalysis *designHandles,
                         const analysis::ObserverWriteAnalysis *observers) {
  analysis::SourceMemoryAnalysis memory(function, canonicalWrites,
                                        designHandles, observers);
  DominanceInfo dominance(function);
  SmallVector<SimRefLoadOp> loads;
  function.walk([&](SimRefLoadOp load) { loads.push_back(load); });
  DenseMap<Value, Value> replacements;
  SmallVector<SimRefLoadOp> forwarded;
  auto resolve = [&](Value value) {
    while (value && replacements.contains(value))
      value = replacements.lookup(value);
    return value;
  };
  for (SimRefLoadOp load : loads) {
    if (canForward && !canForward(load))
      continue;
    Value previous = resolve(memory.getForwarded(load));
    OpBuilder builder(load);
    if (auto field = memory.getSubelementSnapshot(load)) {
      Value aggregate = resolve(field->aggregate);
      if (dominance.dominates(aggregate, load)) {
        previous = aggregate;
        for (int64_t index : field->indices) {
          Type type = getAggregateElementType(previous.getType(), index);
          previous = isa<PackedUnionType>(previous.getType())
                         ? SimUnionExtractOp::create(builder, load.getLoc(),
                                                     type, previous, index)
                               .getResult()
                         : SimAggregateExtractOp::create(builder, load.getLoc(),
                                                         type, previous, index)
                               .getResult();
        }
      }
    } else if (auto element = memory.getElementSnapshot(load)) {
      Value aggregate = resolve(element->aggregate);
      if (dominance.dominates(aggregate, load))
        previous =
            SimArrayDynExtractOp::create(builder, load.getLoc(), load.getType(),
                                         aggregate, resolve(element->index));
    } else if (auto slice = memory.getSliceSnapshot(load)) {
      Value aggregate = resolve(slice->aggregate);
      if (dominance.dominates(aggregate, load)) {
        Type scalar = getPackedScalarType(aggregate.getType());
        if (aggregate.getType() != scalar)
          aggregate = SimPackedFlattenOp::create(builder, load.getLoc(), scalar,
                                                 aggregate);
        Value offset = resolve(dyn_cast<Value>(slice->offset));
        if (!offset) {
          auto constant = cast<IntegerAttr>(cast<Attribute>(slice->offset));
          offset = arith::ConstantOp::create(builder, load.getLoc(), constant);
        }
        Type result = getPackedScalarType(load.getType());
        unsigned width = *getPackedWidth(result);
        Type physical = isa<LogicType>(scalar)
                            ? Type(LogicType::get(function.getContext(), width))
                            : Type(builder.getIntegerType(width));
        if (isa<LogicType>(scalar))
          previous = SimLogicDynExtractOp::create(builder, load.getLoc(),
                                                  physical, aggregate, offset);
        else
          previous = SimBitsDynExtractOp::create(builder, load.getLoc(),
                                                 physical, aggregate, offset);
        if (physical != result) {
          if (isa<LogicType>(physical))
            previous = SimLogicToBitsOp::create(builder, load.getLoc(), result,
                                                previous);
          else
            previous = SimLogicFromBitsOp::create(builder, load.getLoc(),
                                                  result, previous);
        }
        if (load.getType() != result)
          previous = SimPackedUnflattenOp::create(builder, load.getLoc(),
                                                  load.getType(), previous);
      }
    }
    if (!previous || previous.getType() != load.getType() ||
        !dominance.dominates(previous, load))
      continue;
    replacements.try_emplace(load.getResult(), previous);
    load.replaceAllUsesWith(previous);
    forwarded.push_back(load);
  }
  // The snapshot facts and replacement keys name load results. Erasing a load
  // inside the loop lets a newly built extract reuse its storage, and resolve
  // would then follow the stale entry to an unrelated value.
  for (SimRefLoadOp load : forwarded)
    load.erase();
  return forwarded.size();
}

} // namespace talos::sim
