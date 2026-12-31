#include "AnalysisTestPasses.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/Pass/Pass.h"
#include "talos/Analysis/NBAConditionAnalysis.h"
#include "talos/Analysis/NBAInfluenceAnalysis.h"
#include "talos/Analysis/SSAValueAnalysis.h"
#include "talos/Analysis/StorageWriteAnalysis.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

using namespace mlir;
namespace {
class NBAInfluenceTestPass
    : public PassWrapper<NBAInfluenceTestPass, OperationPass<ModuleOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(NBAInfluenceTestPass)
  StringRef getArgument() const final { return "test-talos-nba-influence"; }
  StringRef getDescription() const final {
    return "print NBA observer influence cones";
  }
  void runOnOperation() final {
    namespace sim = talos::sim;
    using Analysis = talos::analysis::NBAInfluenceAnalysis;
    using Resource = talos::schedule::ComputeResourceKind;
    getOperation().walk([&](sim::SimDesignOp design) {
      SmallVector<Analysis::Root> roots, seeds;
      design.walk([&](sim::SimStorageDeclOp op) {
        roots.emplace_back(Resource::Storage, op.getId());
        if (op->hasAttr("test.observer"))
          seeds.push_back(roots.back());
      });
      design.walk([&](sim::SimNetDeclOp op) {
        roots.emplace_back(Resource::Net, op.getId());
        if (op->hasAttr("test.observer"))
          seeds.push_back(roots.back());
      });
      Analysis analysis(design, seeds);
      llvm::errs() << "influence " << design.getSymName() << '\n';
      for (auto root : roots)
        llvm::errs() << (root.first == Resource::Storage ? "storage " : "net ")
                     << root.second
                     << " observed=" << analysis.mayReachObserver(root)
                     << " unread=" << analysis.isNeverRead(root) << '\n';
    });
    markAllAnalysesPreserved();
  }
};
class NBAConditionTestPass
    : public PassWrapper<NBAConditionTestPass, OperationPass<ModuleOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(NBAConditionTestPass)
  StringRef getArgument() const final { return "test-talos-nba-conditions"; }
  StringRef getDescription() const final {
    return "print the waits whose condition sees the order of NBAs";
  }
  void runOnOperation() final {
    getOperation().walk([&](talos::sim::SimDesignOp design) {
      talos::analysis::NBAConditionAnalysis analysis(design);
      llvm::errs() << "conditions " << design.getSymName()
                   << " order=" << analysis.maySeeOrder() << '\n';
      for (auto condition : analysis.getConditions())
        llvm::errs() << "wait " << condition.process << " block "
                     << condition.block << '\n';
    });
    markAllAnalysesPreserved();
  }
};
class StorageWriteAnalysisTestPass
    : public PassWrapper<StorageWriteAnalysisTestPass,
                         OperationPass<ModuleOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(StorageWriteAnalysisTestPass)
  StorageWriteAnalysisTestPass() = default;
  StorageWriteAnalysisTestPass(const StorageWriteAnalysisTestPass &other)
      : PassWrapper(other) {}
  Option<std::string> functions{*this, "functions", llvm::cl::init("")};
  Option<bool> uniform{*this, "uniform", llvm::cl::init(false)};
  Option<bool> execution{*this, "execution", llvm::cl::init(true)};
  StringRef getArgument() const final { return "test-talos-storage-writes"; }
  StringRef getDescription() const final {
    return "print storage-write lattice facts";
  }
  void runOnOperation() final {
    if (uniform) {
      getOperation().walk([&](talos::sim::SimDesignOp design) {
        SymbolTable symbols(design);
        talos::analysis::HandleDataflowAnalysis handles(design);
        llvm::StringMap<SmallVector<Operation *, 1>> users;
        auto uses = SymbolTable::getSymbolUses(&design.getBody());
        if (!uses)
          return signalPassFailure();
        for (const auto &use : *uses)
          users[use.getSymbolRef().getRootReference().getValue()].push_back(
              use.getUser());
        auto roots = talos::analysis::getStorageCopySources(
            design, handles, symbols, users, /*collectMasks=*/true);
        for (auto decl : design.getOps<talos::sim::SimStorageDeclOp>())
          llvm::errs() << "storage " << decl.getId()
                       << " uniform=" << roots.uniform.contains(decl.getId())
                       << " direct=" << roots.direct.contains(decl.getId())
                       << '\n';
        for (auto decl : design.getOps<talos::sim::SimStorageDeclOp>())
          if (auto mask = roots.possibleOnes.find(decl.getId());
              mask != roots.possibleOnes.end())
            llvm::errs() << "storage " << decl.getId()
                         << " possible ones=" << mask->second.getZExtValue()
                         << '\n';
      });
      markAllAnalysesPreserved();
      return;
    }
    getOperation().walk([&](talos::sim::SimFuncOp function) {
      if (!functions.empty() && function.getSymName() != functions)
        return;
      talos::analysis::HandleDataflowAnalysis handles(
          function->getParentOfType<talos::sim::SimDesignOp>());
      talos::analysis::StorageWriteAnalysis analysis(
          function, handles.analyze(function), execution);
      llvm::errs() << "function " << function.getSymName() << '\n';
      SmallVector<Operation *> writes;
      function.walk([&](Operation *op) {
        Value destination;
        if (auto store = dyn_cast<talos::sim::SimRefStoreOp>(op))
          destination = store.getReference();
        else if (auto enqueue = dyn_cast<talos::sim::SimNBAEnqueueOp>(op))
          destination = enqueue.getDestination();
        if (!destination)
          return;
        llvm::errs() << "write " << writes.size()
                     << " once=" << analysis.executesAtMostOnce(op) << ' ';
        analysis.lookup(destination).print(llvm::errs());
        auto certificate = analysis.getHandles().certificates.find(destination);
        llvm::errs() << " fixed="
                     << (certificate !=
                             analysis.getHandles().certificates.end() &&
                         certificate->second.constantAddress)
                     << " direct="
                     << analysis.hasDirectDynamicSelection(destination);
        auto effect = analysis.getHandles().facts.find(destination);
        if (effect != analysis.getHandles().facts.end())
          llvm::errs() << " effect=" << effect->second.low << ':'
                       << effect->second.width
                       << " dynamic=" << effect->second.dynamic;
        llvm::errs() << '\n';
        writes.push_back(op);
      });
      if (!execution)
        return;
      for (auto [i, lhs] : llvm::enumerate(writes))
        for (auto [j, rhs] : llvm::enumerate(writes))
          if (i < j)
            llvm::errs() << "pair " << i << ',' << j << " exclusive="
                         << analysis.mutuallyExclusive(lhs, rhs) << '\n';
    });
    markAllAnalysesPreserved();
  }
};

class StorageFlowTestPass
    : public PassWrapper<StorageFlowTestPass, OperationPass<ModuleOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(StorageFlowTestPass)
  StringRef getArgument() const final { return "test-talos-storage-flow"; }
  StringRef getDescription() const final {
    return "print activation definitions and lifetime execution bounds";
  }
  void runOnOperation() final {
    namespace sim = talos::sim;
    getOperation().walk([&](sim::SimFuncOp function) {
      SmallVector<Operation *> definitions;
      function.walk([&](sim::SimRefStoreOp op) { definitions.push_back(op); });
      auto isBarrier = [](Operation *op) {
        return sim::isSuspensionOp(op) ||
               isa<sim::SimCallOp, sim::SimSpawnOp>(op);
      };
      talos::analysis::MustDefinitionAnalysis must(function, definitions,
                                                   isBarrier);
      talos::analysis::NoBarrierAnalysis prefix(function, isBarrier);
      talos::analysis::WriteExecutionBounds lifetime(
          function, definitions, true,
          talos::analysis::ExecutionWindow::Unbounded);
      talos::analysis::WriteExecutionBounds activation(
          function, definitions, true,
          talos::analysis::ExecutionWindow::Activation);
      llvm::errs() << "function " << function.getSymName() << '\n';
      for (auto [index, definition] : llvm::enumerate(definitions))
        llvm::errs() << "definition " << index << " lifetime-once="
                     << lifetime.executesAtMostOnce(definition)
                     << " activation-once="
                     << activation.executesAtMostOnce(definition) << '\n';
      unsigned read = 0;
      function.walk([&](sim::SimRefLoadOp load) {
        llvm::errs() << "read " << read++
                     << " prefix=" << prefix.isSafeBefore(load) << " must=";
        for (auto [index, definition] : llvm::enumerate(definitions))
          if (must.containsBefore(definition, load))
            llvm::errs() << index << ',';
        llvm::errs() << '\n';
      });
    });
    markAllAnalysesPreserved();
  }
};

class SemanticRootsTestPass
    : public PassWrapper<SemanticRootsTestPass, OperationPass<ModuleOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(SemanticRootsTestPass)
  StringRef getArgument() const final { return "test-talos-semantic-roots"; }
  StringRef getDescription() const final {
    return "print CFG semantic value roots";
  }
  void runOnOperation() final {
    getOperation().walk([&](talos::sim::SimFuncOp function) {
      talos::analysis::SemanticValueRootAnalysis roots(function);
      DenseMap<Block *, unsigned> blocks;
      for (auto [index, block] : llvm::enumerate(function.getBody()))
        blocks[&block] = index;
      function.walk([&](Operation *op) {
        auto query = op->getAttrOfType<StringAttr>("test.root");
        if (!query)
          return;
        Value root = roots.lookup(op->getOperand(0));
        llvm::errs() << query.getValue() << ": ";
        if (auto argument = dyn_cast<BlockArgument>(root))
          llvm::errs() << "block " << blocks.lookup(argument.getOwner())
                       << " argument " << argument.getArgNumber();
        else if (Operation *definition = root.getDefiningOp()) {
          if (auto name = definition->getAttrOfType<StringAttr>("test.value"))
            llvm::errs() << name.getValue();
          else
            llvm::errs() << definition->getName();
        }
        llvm::errs() << '\n';
      });
    });
    markAllAnalysesPreserved();
  }
};
} // namespace
void talos::registerStorageWriteAnalysisTestPass() {
  PassRegistration<NBAConditionTestPass>();
  PassRegistration<NBAInfluenceTestPass>();
  PassRegistration<StorageWriteAnalysisTestPass>();
  PassRegistration<StorageFlowTestPass>();
  PassRegistration<SemanticRootsTestPass>();
}
