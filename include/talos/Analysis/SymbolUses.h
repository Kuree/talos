//===- SymbolUses.h - Symbol uses without attribute dictionaries -*- C++ -*-===//
//
// MLIR's SymbolTable::getSymbolUses walks every operation's attribute
// dictionary. For an operation that stores inherent attributes as properties,
// that dictionary is rebuilt and uniqued on every request, and every nested
// attribute is walked again for each operation that shares it. The scanner
// here reports the same uses, reading attributes in place and searching each
// distinct attribute value once.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_ANALYSIS_SYMBOLUSES_H
#define TALOS_ANALYSIS_SYMBOLUSES_H

#include "mlir/IR/BuiltinAttributes.h"
#include "mlir/IR/Operation.h"
#include "mlir/IR/SymbolTable.h"
#include "mlir/Support/LLVM.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/STLFunctionalExtras.h"

#include <optional>
#include <vector>

namespace talos::analysis {

/// The callbacks of a scanner must not use that scanner.
class SymbolUseScanner {
public:
  /// Calls `callback` with each symbol reference held by the attributes of
  /// `op` itself: the references `mlir::SymbolTable::getSymbolUses` reports
  /// for `op`, in no particular order. A reference nested inside another
  /// reference is not a use of its own. A reference that occurs more than once
  /// in `op` may be reported more than once.
  void forEachOwnUse(mlir::Operation *op,
                     llvm::function_ref<void(mlir::SymbolRefAttr)> callback);

  /// Calls `callback` with each use within `from`, as
  /// `mlir::SymbolTable::getSymbolUses(from)` lists them: the uses of `from`
  /// and of the operations nested in it, operation by operation in the same
  /// order, except inside nested symbol tables. Within one operation the uses
  /// come in no particular order and may repeat, as for forEachOwnUse. Each symbol table whose
  /// region this leaves out, `from` included, is passed to `nestedTable`.
  /// Fails, like that
  /// function, when an operation that may be an unknown symbol table is met.
  mlir::LogicalResult forEachUse(
      mlir::Operation *from,
      llvm::function_ref<void(mlir::Operation *, mlir::SymbolRefAttr)>
          callback,
      llvm::function_ref<void(mlir::Operation *)> nestedTable = nullptr);

  /// Exactly `mlir::SymbolTable::getSymbolUses(from)`: the same uses in the
  /// same order, or std::nullopt where it fails. Within one operation, its
  /// uses come by attribute name, each reference once, as its walk of the
  /// operation's attribute dictionary reports them.
  std::optional<mlir::SymbolTable::UseRange>
  getSymbolUses(mlir::Operation *from);
  /// Exactly `mlir::SymbolTable::getSymbolUses(from)` for a region.
  std::optional<mlir::SymbolTable::UseRange> getSymbolUses(mlir::Region *from);

private:
  /// The references a walk of `value` meets, in walk order, each once.
  llvm::ArrayRef<mlir::SymbolRefAttr> referencesIn(mlir::Attribute value);
  /// Calls `callback` with the uses `op`'s own attributes hold, in the order
  /// of `getSymbolUses`.
  void forEachOrderedOwnUse(mlir::Operation *op,
                            llvm::function_ref<void(mlir::SymbolRefAttr)>
                                callback);
  /// Appends the uses within `regions`, as getSymbolUses lists them; fails
  /// where it would.
  mlir::LogicalResult
  appendRegionUses(mlir::MutableArrayRef<mlir::Region> regions,
                   std::vector<mlir::SymbolTable::SymbolUse> &uses);

  /// The references a walk of each attribute value meets, in walk order.
  llvm::DenseMap<mlir::Attribute, llvm::SmallVector<mlir::SymbolRefAttr, 1>>
      referencesByValue;
};

/// The users of each symbol within a symbol table, in the order
/// `mlir::SymbolUserMap` lists them.
class SymbolUsers {
public:
  /// Collects the users of the symbols in the symbol tables nested within
  /// `root`, and in `root` itself if it is one. Fails, where SymbolUserMap
  /// would assert, when an operation that may be an unknown symbol table is
  /// met.
  mlir::LogicalResult build(mlir::SymbolTableCollection &symbolTables,
                            mlir::Operation *root);

  /// The operations that reference `symbol`, each once.
  llvm::ArrayRef<mlir::Operation *> getUsers(mlir::Operation *symbol) const {
    auto found = usersBySymbol.find(symbol);
    if (found == usersBySymbol.end())
      return {};
    return found->second;
  }

private:
  /// Collects the users of the symbols that the operations directly inside
  /// `table` reach.
  mlir::LogicalResult
  collect(mlir::SymbolTableCollection &symbolTables, mlir::Operation *table,
          llvm::function_ref<void(mlir::Operation *)> nestedTable);

  SymbolUseScanner scanner;
  llvm::DenseMap<mlir::Operation *, llvm::SmallVector<mlir::Operation *, 2>>
      usersBySymbol;
};

} // namespace talos::analysis

#endif // TALOS_ANALYSIS_SYMBOLUSES_H
