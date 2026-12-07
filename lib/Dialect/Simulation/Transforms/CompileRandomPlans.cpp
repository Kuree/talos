//===- CompileRandomPlans.cpp - Materialize exact random plans -----------===//

#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/Transforms/Passes.h"
#include "talos/Runtime/Runtime.h"
#include "talos/Solver/ConstraintSolver.h"

#include "mlir/IR/BuiltinOps.h"

#include "llvm/ADT/DenseMap.h"

using namespace mlir;

namespace talos {
#define GEN_PASS_DEF_TALOSSIMCOMPILERANDOMPLANSPASS
#include "talos/Dialect/Simulation/Transforms/Passes.h.inc"

namespace {
uint32_t read32(const uint8_t *p) {
  uint32_t value = 0;
  for (unsigned byte = 0; byte != 4; ++byte)
    value |= uint32_t(p[byte]) << (byte * 8);
  return value;
}

using PlanCache = llvm::DenseMap<std::pair<StringAttr, Attribute>, StringAttr>;

template <typename Op> LogicalResult compile(Op op, PlanCache &cache) {
  StringRef bytes = op.getProgram();
  if (bytes.size() < TALOS_RT_RANDOM_PROGRAM_HEADER_SIZE)
    return op.emitOpError("has a truncated random program");
  const auto *data = reinterpret_cast<const uint8_t *>(bytes.data());
  uint32_t flags = read32(data + 20);
  if ((flags & TALOS_RT_RANDOM_PROGRAM_HAS_SAMPLER_PLAN) ||
      !(flags & (TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM |
                 TALOS_RT_RANDOM_PROGRAM_EXACT_WEIGHTED)))
    return success();
  std::vector<uint32_t> captures;
  for (Value capture : op.getCaptures()) {
    auto integer = dyn_cast<IntegerType>(capture.getType());
    captures.push_back(integer ? integer.getWidth()
                               : sim::managedHandleBitWidth);
  }
  SmallVector<int32_t> widths(captures.begin(), captures.end());
  auto key = std::make_pair(op.getProgramAttr(),
                            DenseI32ArrayAttr::get(op->getContext(), widths));
  if (auto found = cache.find(key); found != cache.end()) {
    op.setProgramAttr(found->second);
    return success();
  }
  auto plan = solver::compileRandomSamplerPlan(data, bytes.size(), captures);
  if (!plan)
    return op->emitError("could not compile an exact random sampling plan");
  std::vector<uint8_t> program(data, data + bytes.size());
  flags |= TALOS_RT_RANDOM_PROGRAM_HAS_SAMPLER_PLAN;
  for (unsigned byte = 0; byte != 4; ++byte)
    program[20 + byte] = static_cast<uint8_t>(flags >> (byte * 8));
  program.insert(program.end(), plan->begin(), plan->end());
  auto compiled =
      StringAttr::get(op->getContext(),
                      StringRef(reinterpret_cast<const char *>(program.data()),
                                program.size()));
  cache.try_emplace(key, compiled);
  op.setProgramAttr(compiled);
  return success();
}

class TalosSimCompileRandomPlansPass final
    : public impl::TalosSimCompileRandomPlansPassBase<
          TalosSimCompileRandomPlansPass> {
public:
  using Base::Base;
  void runOnOperation() override {
    // Shared residual attributes with identical capture layouts are compiled
    // once. Repeated cyclic probes must not multiply Z3 construction work by
    // the number of operations that refer to the same lowered constraint.
    PlanCache cache;
    WalkResult result = getOperation()->walk([&](Operation *op) {
      LogicalResult compiled = success();
      if (auto narrow = dyn_cast<sim::SimRandomSolveOp>(op))
        compiled = compile(narrow, cache);
      else if (auto wide = dyn_cast<sim::SimRandomSolveWideOp>(op))
        compiled = compile(wide, cache);
      else if (auto stage = dyn_cast<sim::SimRandomFunctionStageOp>(op))
        compiled = compile(stage, cache);
      else if (auto cyclic = dyn_cast<sim::SimRandomCycleSampleOp>(op))
        compiled = compile(cyclic, cache);
      return failed(compiled) ? WalkResult::interrupt() : WalkResult::advance();
    });
    if (result.wasInterrupted())
      signalPassFailure();
  }
};
} // namespace
} // namespace talos
