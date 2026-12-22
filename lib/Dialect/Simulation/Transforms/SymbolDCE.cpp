//===- SymbolDCE.cpp - Erase the unused symbols of a design ---------------===//
//
// The same algorithm as MLIR's symbol-dce (mlir/lib/Transforms/SymbolDCE.cpp),
// with the symbol uses of each live operation collected by SymbolUseScanner
// instead of SymbolTable::getSymbolUses.
//
//===----------------------------------------------------------------------===//

#include "talos/Analysis/SymbolUses.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/Transforms/Passes.h"

#include "mlir/IR/SymbolTable.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/STLExtras.h"

#include <optional>
#include <utility>

using namespace mlir;

namespace talos {

#define GEN_PASS_DEF_TALOSSIMSYMBOLDCEPASS
#include "talos/Dialect/Simulation/Transforms/Passes.h.inc"

namespace {

/// The live symbols of one run, found as MLIR's SymbolDCE::computeLiveness
/// finds them.
class SymbolLiveness {
public:
  explicit SymbolLiveness(bool check) : check(check) {}

  /// Marks the symbols of `table` that a live operation reaches. `hidden` is
  /// true when no operation outside `table` can name its symbols.
  LogicalResult compute(Operation *table, bool hidden);

  bool isLive(Operation *symbol) const { return live.contains(symbol); }

  /// The symbol tables whose liveness was computed. A symbol table missing
  /// here lies within a symbol that is not live.
  ArrayRef<Operation *> getTables() const { return tables; }

private:
  /// Fails when `uses` are not the uses MLIR's walk finds within `op`.
  LogicalResult
  checkUses(Operation *op,
            ArrayRef<std::pair<Operation *, SymbolRefAttr>> uses);

  bool check;
  llvm::DenseSet<Operation *> live;
  SmallVector<Operation *> tables;
  SymbolTableCollection symbolTables;
  analysis::SymbolUseScanner scanner;
};

LogicalResult SymbolLiveness::compute(Operation *table, bool hidden) {
  tables.push_back(table);
  SmallVector<Operation *, 16> worklist;
  for (Block &block : table->getRegion(0))
    for (Operation &op : block) {
      auto symbol = dyn_cast<SymbolOpInterface>(&op);
      if (!symbol) {
        worklist.push_back(&op);
        continue;
      }
      bool discardable =
          (hidden || symbol.isPrivate()) && symbol.canDiscardOnUseEmpty();
      if (!discardable && live.insert(&op).second)
        worklist.push_back(&op);
    }

  SmallVector<Operation *, 4> resolved;
  SmallVector<std::pair<Operation *, SymbolRefAttr>> checked;
  while (!worklist.empty()) {
    Operation *op = worklist.pop_back_val();
    if (op->hasTrait<OpTrait::SymbolTable>()) {
      auto symbol = dyn_cast<SymbolOpInterface>(op);
      if (failed(compute(op, hidden || !symbol || symbol.isPrivate())))
        return failure();
    } else {
      // Symbol tables nested in a live operation's regions are scopes of
      // their own; find them through the operations that have regions.
      for (Region &region : op->getRegions())
        for (Operation &nested : region.getOps())
          if (nested.getNumRegions())
            worklist.push_back(&nested);
    }

    // Uses are collected from the operations directly inside a symbol
    // table, each together with the operations nested in it; the nested
    // operations queued above only look for symbol tables.
    Operation *parent = op->getParentOp();
    if (!parent->hasTrait<OpTrait::SymbolTable>())
      continue;
    checked.clear();
    if (failed(scanner.forEachUse(
            op, [&](Operation *user, SymbolRefAttr reference) {
              if (check)
                checked.emplace_back(user, reference);
              resolved.clear();
              // A reference that does not resolve keeps nothing live, not
              // even the symbols its resolved prefix names.
              if (failed(symbolTables.lookupSymbolIn(parent, reference,
                                                     resolved)))
                return;
              for (Operation *symbol : resolved)
                if (live.insert(symbol).second)
                  worklist.push_back(symbol);
            })))
      return op->emitError()
             << "operation contains potentially unknown symbol table, "
                "meaning that we can't reliable compute symbol uses";
    if (check && failed(checkUses(op, checked)))
      return failure();
  }
  return success();
}

LogicalResult SymbolLiveness::checkUses(
    Operation *op, ArrayRef<std::pair<Operation *, SymbolRefAttr>> uses) {
  std::optional<SymbolTable::UseRange> expected =
      SymbolTable::getSymbolUses(op);
  llvm::DenseSet<std::pair<Operation *, Attribute>> found, walked;
  for (auto [user, reference] : uses)
    found.insert({user, reference});
  if (expected)
    for (const SymbolTable::SymbolUse &use : *expected)
      walked.insert({use.getUser(), use.getSymbolRef()});
  if (expected && found == walked)
    return success();
  return op->emitError() << "symbol uses differ from MLIR's walk: "
                         << found.size() << " found, " << walked.size()
                         << " walked";
}

/// The dispatch tables of an interface class index its methods by ordinal.
/// Closes the gaps that erased methods left; calls name a method by symbol.
void renumberInterfaceMethods(Operation *design) {
  llvm::MapVector<StringRef, SmallVector<sim::SimClassMethodDeclOp>> interfaces;
  for (auto method : design->getRegion(0).getOps<sim::SimClassMethodDeclOp>())
    if (method.getInterfaceOrdinalAttr())
      interfaces[method.getOwner()].push_back(method);
  Builder builder(design->getContext());
  for (auto &entry : interfaces) {
    llvm::sort(entry.second, [](auto lhs, auto rhs) {
      return *lhs.getInterfaceOrdinal() < *rhs.getInterfaceOrdinal();
    });
    for (auto [ordinal, method] : llvm::enumerate(entry.second))
      if (*method.getInterfaceOrdinal() != ordinal)
        method.setInterfaceOrdinalAttr(builder.getI64IntegerAttr(ordinal));
  }
}

class TalosSimSymbolDCEPass
    : public impl::TalosSimSymbolDCEPassBase<TalosSimSymbolDCEPass> {
public:
  using Base::Base;

  void runOnOperation() override {
    Operation *design = getOperation();
    // The design is hidden when nothing outside it can name its symbols.
    bool hidden = true;
    if (auto symbol = dyn_cast<SymbolOpInterface>(design);
        symbol && design->getParentOp())
      hidden = symbol.isPrivate();

    SymbolLiveness liveness(check);
    if (failed(liveness.compute(design, hidden)))
      return signalPassFailure();

    // MLIR walks the whole design for its symbol tables; the others lie
    // within symbols that are erased with everything inside them.
    for (Operation *table : liveness.getTables())
      for (Block &block : table->getRegion(0))
        for (Operation &op : llvm::make_early_inc_range(block))
          if (isa<SymbolOpInterface>(&op) && !liveness.isLive(&op))
            op.erase();
    renumberInterfaceMethods(design);
  }
};

} // namespace
} // namespace talos
