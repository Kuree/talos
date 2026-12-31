//===- NarrowMonitorReads.cpp - The bits that a $monitor watches ----------===//

#include "talos/Analysis/DemandedBitAnalysis.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/Transforms/Passes.h"

#include "mlir/IR/IRMapping.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"
#include "mlir/Interfaces/ViewLikeInterface.h"

#include "llvm/ADT/SmallPtrSet.h"

#include <optional>

using namespace mlir;

namespace talos {

#define GEN_PASS_DEF_TALOSSIMNARROWMONITORREADSPASS
#include "talos/Dialect/Simulation/Transforms/Passes.h.inc"

namespace {

bool isStateRead(Operation *operation) {
  return isa<sim::SimRefLoadOp, sim::SimNetReadOp>(operation);
}

/// A selection whose place in the source is fixed.
bool isConstantView(Operation *operation) {
  return isa<sim::SimRefExtractOp, sim::SimNetExtractOp,
             sim::SimRefSubelementOp>(operation) &&
         operation->getNumOperands() == 1;
}

/// Whether `observer` reads state only through its arguments. A dependency on
/// a captured variable then stands for the reads of that argument alone.
bool readsOnlyArguments(sim::SimFuncOp observer) {
  if (observer.isExternal())
    return false;
  WalkResult walk = observer.walk([&](Operation *operation) {
    if (operation == observer || operation->hasTrait<OpTrait::IsTerminator>())
      return WalkResult::advance();
    if (!isStateRead(operation))
      return isMemoryEffectFree(operation) && !isa<CallOpInterface>(operation)
                 ? WalkResult::advance()
                 : WalkResult::interrupt();
    Value source = operation->getOperand(0);
    while (Operation *view = source.getDefiningOp()) {
      if (!isConstantView(view))
        return WalkResult::interrupt();
      source = view->getOperand(0);
    }
    return isa<BlockArgument>(source) &&
                   cast<BlockArgument>(source).getOwner()->isEntryBlock()
               ? WalkResult::advance()
               : WalkResult::interrupt();
  });
  return !walk.wasInterrupted();
}

/// The part of `dependency` that `observer` uses of its argument `argument`,
/// as a view that `builder` makes, or `dependency` itself.
Value narrow(OpBuilder &builder, Value dependency, Value argument,
             const analysis::DemandedBitAnalysis &demands) {
  while (argument.hasOneUse() && isConstantView(*argument.user_begin())) {
    Operation *view = *argument.user_begin();
    IRMapping mapping;
    mapping.map(argument, dependency);
    dependency = builder.clone(*view, mapping)->getResult(0);
    argument = view->getResult(0);
  }
  std::optional<llvm::APInt> used;
  for (Operation *user : argument.getUsers()) {
    if (!isStateRead(user))
      return dependency;
    Value value = user->getResult(0);
    if (!isa<IntegerType, sim::LogicType>(value.getType()))
      return dependency;
    if (value.use_empty())
      continue;
    const llvm::APInt *mask = demands.get(value);
    if (!mask || mask->getBitWidth() != sim::getPackedWidth(value.getType()))
      return dependency;
    used = used ? *used | *mask : *mask;
  }
  if (!used || used->isZero() || used->isAllOnes())
    return dependency;
  const unsigned low = used->countr_zero();
  const unsigned width = used->getActiveBits() - low;
  if (width == used->getBitWidth())
    return dependency;
  MLIRContext *context = builder.getContext();
  Location location = dependency.getLoc();
  auto ref = dyn_cast<sim::RefType>(dependency.getType());
  Type whole = ref ? ref.getElementType()
                   : cast<sim::NetType>(dependency.getType()).getElementType();
  Type part;
  if (isa<sim::LogicType>(whole))
    part = sim::LogicType::get(context, width);
  else if (isa<IntegerType>(whole))
    part = builder.getIntegerType(width);
  else
    return dependency;
  if (ref)
    return sim::SimRefExtractOp::create(
        builder, location, sim::RefType::get(context, part), dependency, low);
  return sim::SimNetExtractOp::create(
      builder, location, sim::NetType::get(context, part), dependency, low);
}

class TalosSimNarrowMonitorReadsPass final
    : public impl::TalosSimNarrowMonitorReadsPassBase<
          TalosSimNarrowMonitorReadsPass> {
public:
  void runOnOperation() override {
    sim::SimDesignOp design = getOperation();
    SmallVector<sim::SimObserverBindOp> bindings;
    for (sim::SimFuncOp function : design.getOps<sim::SimFuncOp>())
      if (sim::has<sim::metadata::PersistentMonitor>(function))
        function.walk([&](sim::SimObserverBindOp binding) {
          bindings.push_back(binding);
        });
    if (bindings.empty())
      return;
    // A function call reserves a dependency for the managed values it
    // might read. When no subroutine reports any such read, these empty
    // groups would only force the monitor to subscribe to static signals.
    bool reportsReads =
        design
            .walk([](Operation *op) {
              return isa<sim::SimObserverManagedReadOp, sim::SimDPICallOp>(op)
                         ? WalkResult::interrupt()
                         : WalkResult::advance();
            })
            .wasInterrupted();
    if (!reportsReads)
      for (sim::SimFuncOp function : design.getOps<sim::SimFuncOp>())
        if (sim::has<sim::metadata::PersistentMonitor>(function))
          function.walk(
              [](sim::SimObserverReadsBeginOp begin) { begin.erase(); });
    SymbolTable symbols(design);
    // The monitors that have an argument with an effect.
    llvm::SmallPtrSet<Operation *, 4> effects;
    for (sim::SimObserverBindOp binding : bindings) {
      auto observer = symbols.lookup<sim::SimFuncOp>(binding.getEvaluator());
      if (!observer || sim::has<sim::metadata::ObserverHasEffects>(observer))
        effects.insert(binding->getParentOfType<sim::SimFuncOp>());
    }
    for (sim::SimObserverBindOp binding : bindings) {
      if (!reportsReads)
        for (unsigned i = binding.getValues().size();
             i > binding.getCaptures().size(); --i)
          if (binding.getValues()[i - 1]
                  .getDefiningOp<sim::SimManagedWatchNullOp>())
            binding->eraseOperand(i - 1);
      auto observer = symbols.lookup<sim::SimFuncOp>(binding.getEvaluator());
      if (!observer ||
          effects.contains(binding->getParentOfType<sim::SimFuncOp>()) ||
          !readsOnlyArguments(observer))
        continue;
      const analysis::DemandedBitAnalysis demands(observer);
      OpBuilder builder(binding);
      const unsigned captures = binding.getCaptures().size();
      // The first argument of an observer is the execution context.
      for (unsigned index = captures; index != binding.getValues().size();
           ++index) {
        Value dependency = binding.getValues()[index];
        if (!isa<sim::RefType, sim::NetType>(dependency.getType()))
          continue;
        std::optional<unsigned> capture;
        unsigned count = 0;
        for (unsigned other = 0; other != captures; ++other)
          if (binding.getValues()[other] == dependency) {
            capture = other;
            ++count;
          }
        if (count != 1)
          continue;
        Value part = narrow(builder, dependency,
                            observer.getArgument(*capture + 1), demands);
        binding->setOperand(index, part);
      }
    }
  }
};
} // namespace
} // namespace talos
