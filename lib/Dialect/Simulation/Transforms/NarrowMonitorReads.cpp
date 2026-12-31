//===- NarrowMonitorReads.cpp - The bits that a $monitor watches ----------===//

#include "talos/Analysis/DemandedBitAnalysis.h"
#include "talos/Analysis/TaskActivationAnalysis.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/Transforms/Passes.h"

#include "mlir/IR/Dominance.h"
#include "mlir/IR/IRMapping.h"
#include "mlir/Interfaces/ViewLikeInterface.h"

#include "llvm/ADT/STLExtras.h"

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

/// Whether evaluating the arguments of `monitor` more or less often can be
/// seen, as with a function that displays something. The line itself is
/// displayed after the comparison.
bool mayShowEvaluations(sim::SimFuncOp monitor) {
  sim::SimMonitorChangedOp compares;
  monitor.walk([&](sim::SimMonitorChangedOp op) { compares = op; });
  DominanceInfo dominance(monitor);
  return monitor
      .walk([&](Operation *operation) {
        if (isa<sim::SimDisplayOp>(operation))
          return compares &&
                         dominance.dominates(compares.getOperation(), operation)
                     ? WalkResult::advance()
                     : WalkResult::interrupt();
        if (isa<sim::SimMonitorCurrentOp, sim::SimMonitorEnabledOp,
                sim::SimMonitorChangedOp, sim::SimMonitorReadOp,
                sim::SimObserverBindOp>(operation) ||
            sim::isSuspensionOp(operation))
          return WalkResult::advance();
        return isa<CallOpInterface>(operation) ||
                       analysis::mayWriteState(operation)
                   ? WalkResult::interrupt()
                   : WalkResult::advance();
      })
      .wasInterrupted();
}

/// The part of the variable or net `dependency` that its monitor uses, as a
/// view that `builder` makes, or `dependency` itself.
Value narrow(OpBuilder &builder, Value dependency,
             const analysis::DemandedBitAnalysis &demands) {
  Value argument = dependency;
  auto getReaders = [&] {
    return llvm::filter_to_vector(argument.getUsers(), [](Operation *user) {
      return !isa<sim::SimObserverBindOp>(user);
    });
  };
  SmallVector<Operation *> readers = getReaders();
  for (; readers.size() == 1 && isConstantView(readers.front());
       readers = getReaders()) {
    Operation *view = readers.front();
    IRMapping mapping;
    mapping.map(argument, dependency);
    dependency = builder.clone(*view, mapping)->getResult(0);
    argument = view->getResult(0);
  }
  std::optional<llvm::APInt> used;
  for (Operation *user : readers) {
    if (!isStateRead(user))
      return dependency;
    Value value = user->getResult(0);
    if (!sim::getPackedScalarType(value.getType()))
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
  whole = sim::getPackedScalarType(whole);
  Type part;
  if (isa_and_nonnull<sim::LogicType>(whole))
    part = sim::LogicType::get(context, width);
  else if (isa_and_nonnull<IntegerType>(whole))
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
    SmallVector<sim::SimFuncOp> monitors;
    for (sim::SimFuncOp function : design.getOps<sim::SimFuncOp>())
      if (sim::has<sim::metadata::PersistentMonitor>(function))
        monitors.push_back(function);
    if (monitors.empty())
      return;
    // A function call reserves a dependency for the managed values it
    // might read. When no subroutine reports any such read, these empty
    // groups would only force the monitor to subscribe to static signals.
    const bool reportsReads =
        design
            .walk([](Operation *op) {
              return isa<sim::SimObserverManagedReadOp, sim::SimDPICallOp>(op)
                         ? WalkResult::interrupt()
                         : WalkResult::advance();
            })
            .wasInterrupted();
    for (sim::SimFuncOp monitor : monitors) {
      if (!reportsReads) {
        monitor.walk([](sim::SimObserverReadsBeginOp begin) { begin.erase(); });
        monitor.walk([](sim::SimSuspendObserveOp wait) {
          sim::remove<sim::metadata::ReportsManagedReads>(wait);
        });
      }
      const bool narrows = !mayShowEvaluations(monitor);
      const analysis::DemandedBitAnalysis demands(monitor);
      monitor.walk([&](sim::SimObserverBindOp binding) {
        OpBuilder builder(binding);
        for (unsigned index = binding.getValues().size();
             index-- > binding.getCaptures().size();) {
          Value dependency = binding.getValues()[index];
          if (!reportsReads &&
              dependency.getDefiningOp<sim::SimManagedWatchNullOp>())
            binding->eraseOperand(index);
          else if (narrows &&
                   isa<sim::RefType, sim::NetType>(dependency.getType()))
            binding->setOperand(index, narrow(builder, dependency, demands));
        }
      });
    }
  }
};
} // namespace
} // namespace talos
