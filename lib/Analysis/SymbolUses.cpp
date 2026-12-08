//===- SymbolUses.cpp - Symbol uses without attribute dictionaries --------===//

#include "talos/Analysis/SymbolUses.h"

#include "mlir/IR/SymbolTable.h"

using namespace mlir;

namespace talos::analysis {

/// An operation of an unloaded dialect with one region may define a symbol
/// table nobody can see into, as for mlir::SymbolTable::getSymbolUses.
static bool isPotentiallyUnknownSymbolTable(Operation *op) {
  return op->getNumRegions() == 1 && !op->getDialect();
}

void SymbolUseScanner::forEachOwnUse(
    Operation *op, function_ref<void(SymbolRefAttr)> callback) {
  auto visit = [&](Attribute value) {
    if (auto reference = dyn_cast<SymbolRefAttr>(value)) {
      callback(reference);
      return;
    }
    // Attributes without elements hold no reference.
    if (isa<StringAttr, IntegerAttr, UnitAttr, FloatAttr, DenseArrayAttr>(
            value))
      return;
    auto [entry, inserted] = referencesByValue.try_emplace(value);
    SmallVector<SymbolRefAttr, 1> &references = entry->second;
    if (inserted)
      value.walk<WalkOrder::PreOrder>([&](SymbolRefAttr reference) {
        references.push_back(reference);
        // The references nested in a reference are part of that use.
        return WalkResult::skip();
      });
    for (SymbolRefAttr reference : references)
      callback(reference);
  };
  // With properties, the raw dictionary holds only the discardable
  // attributes; the inherent ones are read from the properties in place.
  for (NamedAttribute named : op->getRawDictionaryAttrs())
    visit(named.getValue());
  // The properties of an unregistered operation are not attributes of it,
  // for MLIR's walk either.
  std::optional<RegisteredOperationName> info = op->getRegisteredInfo();
  if (!op->getPropertiesStorageSize() || !info)
    return;
  for (StringAttr name : info->getAttributeNames()) {
    // Segment sizes are integer arrays, rebuilt as attributes on each read.
    if (name.getValue() == "operandSegmentSizes" ||
        name.getValue() == "resultSegmentSizes")
      continue;
    if (std::optional<Attribute> value = op->getInherentAttr(name.getValue());
        value && *value)
      visit(*value);
  }
}

LogicalResult SymbolUseScanner::forEachUse(
    Operation *from, function_ref<void(Operation *, SymbolRefAttr)> callback,
    function_ref<void(Operation *)> nestedTable) {
  if (isPotentiallyUnknownSymbolTable(from))
    return failure();
  forEachOwnUse(from, [&](SymbolRefAttr use) { callback(from, use); });
  // A nested symbol table is a new scope: its uses are not uses here.
  if (from->hasTrait<OpTrait::SymbolTable>()) {
    if (nestedTable)
      nestedTable(from);
    return success();
  }
  SmallVector<Region *, 4> worklist(
      llvm::make_pointer_range(from->getRegions()));
  while (!worklist.empty())
    for (Operation &op : worklist.pop_back_val()->getOps()) {
      if (isPotentiallyUnknownSymbolTable(&op))
        return failure();
      forEachOwnUse(&op, [&](SymbolRefAttr use) { callback(&op, use); });
      if (op.hasTrait<OpTrait::SymbolTable>()) {
        if (nestedTable)
          nestedTable(&op);
        continue;
      }
      for (Region &region : op.getRegions())
        worklist.push_back(&region);
    }
  return success();
}

LogicalResult
SymbolUsers::collect(SymbolTableCollection &symbolTables, Operation *table,
                     function_ref<void(Operation *)> nestedTable) {
  SmallVector<Operation *, 4> symbols;
  for (Operation &op : table->getRegion(0).getOps()) {
    if (failed(scanner.forEachUse(
            &op,
            [&](Operation *user, SymbolRefAttr reference) {
              symbols.clear();
              // As SymbolUserMap does, a nested reference that fails to
              // resolve still names the symbols resolved before the failure.
              (void)symbolTables.lookupSymbolIn(table, reference, symbols);
              for (Operation *symbol : symbols) {
                // Each operation's uses are reported together, so a repeated
                // user is the last one.
                SmallVector<Operation *, 2> &users = usersBySymbol[symbol];
                if (users.empty() || users.back() != user)
                  users.push_back(user);
              }
            },
            nestedTable)))
      return failure();
  }
  return success();
}

LogicalResult SymbolUsers::build(SymbolTableCollection &symbolTables,
                                 Operation *root) {
  usersBySymbol.clear();
  // SymbolUserMap visits the symbol tables nested within `root` before the
  // tables around them. When `root` is the only one, it is visited alone.
  if (root->hasTrait<OpTrait::SymbolTable>()) {
    bool nested = false;
    if (failed(collect(symbolTables, root,
                       [&](Operation *) { nested = true; })))
      return failure();
    if (!nested)
      return success();
    usersBySymbol.clear();
  }
  LogicalResult result = success();
  SymbolTable::walkSymbolTables(
      root, /*allSymUsesVisible=*/false, [&](Operation *table, bool) {
        if (succeeded(result))
          result = collect(symbolTables, table, nullptr);
      });
  return result;
}

} // namespace talos::analysis
