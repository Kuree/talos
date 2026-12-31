//===- ElementWatchTable.h - Element watch constants -----------*- C++ -*-===//
#ifndef TALOS_DIALECT_SIMULATION_ELEMENTWATCHTABLE_H
#define TALOS_DIALECT_SIMULATION_ELEMENTWATCHTABLE_H

#include "talos/Dialect/Simulation/SimulationOps.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringExtras.h"
#include <string>

namespace talos::sim {

/// Each watched element has a fixed representation. Reals compare by
/// their stored bits too (9.4.2), including the sign of zero.
inline std::optional<unsigned> getElementWatchWidth(mlir::Type type) {
  if (type.isF32() || type.isF64())
    return type.getIntOrFloatBitWidth();
  return getPackedWidth(type);
}

struct ElementWatchEntry {
  uint64_t key = 0;
  std::string text;
  uint64_t low = 0;
  uint64_t width = 0;
  bool isString = false;
};

inline std::optional<llvm::SmallVector<ElementWatchEntry>>
parseElementWatchEntries(SimManagedWatchOp watch) {
  if (!watch || watch.getKind() != ManagedWatchKind::Element ||
      !watch.getElement())
    return std::nullopt;
  auto ref = mlir::dyn_cast<RefType>(watch.getInput().getType());
  if (!ref)
    return std::nullopt;
  mlir::Type container = ref.getElementType();
  if (!mlir::isa<QueueType, DynamicArrayType, AssocArrayType>(container))
    return std::nullopt;
  mlir::Type element = getContainerElement(container);
  if (!element || !getElementWatchWidth(element))
    return std::nullopt;
  bool isString = false;
  if (auto assoc = mlir::dyn_cast<AssocArrayType>(container)) {
    mlir::Type keyType = assoc.getKeyType();
    if (mlir::isa<StringType>(keyType))
      isString = true;
    else {
      std::optional<unsigned> keyWidth = getPackedWidth(keyType);
      if (!keyWidth || *keyWidth > 64 || !getPackedScalarType(keyType))
        return std::nullopt;
    }
  }
  llvm::SmallVector<ElementWatchEntry> entries;
  llvm::ArrayRef<int64_t> bits = *watch.getElement();
  while (!bits.empty()) {
    if (bits.size() < 3)
      return std::nullopt;
    ElementWatchEntry entry;
    entry.key = static_cast<uint64_t>(bits[0]);
    entry.low = static_cast<uint64_t>(bits[1]);
    entry.width = static_cast<uint64_t>(bits[2]);
    entry.isString = isString;
    bits = bits.drop_front(3);
    if (isString) {
      if (entry.key > bits.size() * sizeof(int64_t))
        return std::nullopt;
      entry.text.assign(reinterpret_cast<const char *>(bits.data()), entry.key);
      bits = bits.drop_front(llvm::divideCeil(entry.key, 8));
    }
    entries.push_back(std::move(entry));
  }
  if (entries.empty())
    return std::nullopt;
  return entries;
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
