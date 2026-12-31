//===- ElementWatchTable.h - Element watch constants -----------*- C++ -*-===//
#ifndef TALOS_DIALECT_SIMULATION_ELEMENTWATCHTABLE_H
#define TALOS_DIALECT_SIMULATION_ELEMENTWATCHTABLE_H

#include "talos/Dialect/Simulation/SimulationOps.h"
#include "llvm/ADT/StringExtras.h"

namespace talos::sim {

/// Each watched element has a fixed representation. Reals compare by
/// their stored bits too (9.4.2), including the sign of zero.
inline std::optional<unsigned> getElementWatchWidth(mlir::Type type) {
  if (type.isF32() || type.isF64())
    return type.getIntOrFloatBitWidth();
  return getPackedWidth(type);
}

/// A single integral index fits in the call. Both tiers keep larger tables
/// in constant storage. String keys carry the byte length in place of the
/// index, followed after the triple by the bytes padded to 64-bit words.
struct ElementWatchTable {
  llvm::StringRef bytes;
  unsigned flags;

  explicit ElementWatchTable(SimManagedWatchOp watch) {
    auto type =
        mlir::cast<RefType>(watch.getInput().getType()).getElementType();
    auto map = mlir::dyn_cast<AssocArrayType>(type);
    bool strings = map && mlir::isa<StringType>(map.getKeyType());
    flags = unsigned(containsFourStateLeaf(getContainerElement(type))) |
            (unsigned(strings) << 1);
    auto words = *watch.getElement();
    if (strings || words.size() != 3)
      bytes = llvm::StringRef(reinterpret_cast<const char *>(words.data()),
                              words.size() * sizeof(int64_t));
  }
  std::string symbol() const {
    return "__talos_element_watch_" + llvm::utohexstr(llvm::hash_value(bytes));
  }
};
} // namespace talos::sim
#endif
