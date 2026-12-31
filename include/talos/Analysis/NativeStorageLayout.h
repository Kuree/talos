//===- NativeStorageLayout.h - LLVM aggregate storage geometry --*- C++ -*-===//

#ifndef TALOS_ANALYSIS_NATIVESTORAGELAYOUT_H
#define TALOS_ANALYSIS_NATIVESTORAGELAYOUT_H

#include "talos/Dialect/Simulation/SimulationAttrs.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/IR/DataLayout.h"
#include "llvm/IR/LLVMContext.h"

#include <optional>

namespace talos::analysis {

/// Whether an activation can always keep a plane buffer on its stack.
inline bool fitsStackBuffer(uint64_t bytes) { return bytes <= 16384; }

/// Whether values of `type` are unpacked aggregates that are too wide for one
/// scalar value.
bool isWideAggregate(mlir::Type type);

/// One worker's LLVM type and DataLayout caches. Packed values are single iN
/// leaves; only unpacked arrays and records introduce LLVM aggregate layout.
class NativeStorageLayout {
public:
  explicit NativeStorageLayout(const llvm::DataLayout &layout)
      : dataLayout(layout) {}
  llvm::Type *getType(mlir::Type type);
  sim::StorageLayoutAttr getEncoding(mlir::Type type);
  const llvm::DataLayout &getDataLayout() const { return dataLayout; }

private:
  llvm::LLVMContext context;
  llvm::DataLayout dataLayout;
  llvm::DenseMap<mlir::Type, llvm::Type *> types;
};

/// Attach target-derived geometry before any executable handles or bit-stream
/// plans are built. A target-independent module retains its existing layout.
mlir::FailureOr<mlir::Type> encodeNativeStorageLayout(mlir::Type type,
                                                      mlir::Operation *scope);
/// For detached code, use the data layout captured from the source module.
mlir::FailureOr<mlir::Type> encodeNativeStorageLayout(mlir::Type type,
                                                      mlir::Operation *scope,
                                                      mlir::StringAttr target);

/// Default X bits of an aggregate, excluding two-state fields and LLVM padding.
/// Padding is always initialized to zero in both execution tiers.
llvm::APInt getDefaultUnknownMask(mlir::Type type);

/// Bits belonging to language values, excluding target ABI padding.
llvm::APInt getLogicalStorageMask(mlir::Type type);

/// The maximal runs of getLogicalStorageMask as (low bit, width), in order,
/// or nullopt past `limit` runs. The work is bounded by `limit`, not by the
/// width of the type.
std::optional<llvm::SmallVector<std::pair<uint64_t, uint64_t>>>
getLogicalStorageRuns(mlir::Type type, size_t limit);

/// The storage planes of a type's default value (IEEE 1800-2023 Table 6-7 and
/// Table 7-1). Unlike getDefaultUnknownMask, which only marks four-state
/// bits, these carry the constant member defaults of unpacked structs
/// (7.2.2): an initialized member holds its initializer's bits instead. The
/// default of an event is a null event, all ones.
struct DefaultStoragePlanes {
  llvm::APInt value;
  llvm::APInt unknown;
};
DefaultStoragePlanes getDefaultStoragePlanes(mlir::Type type);

/// Whether the default of `type` is more than zero or unknown bits: its fixed
/// storage holds a declared struct member default or an event.
bool hasExplicitDefault(mlir::Type type);

/// Whether member `index` of `type`, an unpacked struct, declares its own
/// default (IEEE 1800-2023 7.2.2), which replaces that of the member's type.
bool hasDeclaredMemberDefault(mlir::Type type, unsigned index);

/// Appends the bit offset, from `offset`, of each event that the fixed storage
/// of `type` holds, in ascending order, other than one a declared member
/// default makes null. An untagged unpacked union holds those of its first
/// member, as which it starts.
void appendEventOffsets(mlir::Type type, uint64_t offset,
                        llvm::SmallVectorImpl<int64_t> &offsets);

/// A nonempty string that a declared struct member default (IEEE 1800-2023
/// 7.2.2) puts at bit `offset` of a value plane. A string is a managed handle,
/// so the default's storage bits hold the empty string there, and the runtime
/// stores the string.
struct StringDefault {
  uint64_t offset;
  llvm::StringRef value;
};

/// Whether the fixed storage of `type` holds a string default.
bool holdsStringDefault(mlir::Type type);

/// Whether `constant` holds a nonempty string.
bool holdsString(sim::FrozenConstantAttr constant);

/// Appends the string defaults of `type`, from bit `offset`, in ascending
/// offset order. An untagged unpacked union holds those of its first member.
void appendStringDefaults(mlir::Type type, uint64_t offset,
                          llvm::SmallVectorImpl<StringDefault> &defaults);

/// Encodes string defaults as the table talos_rt_v1_strings_create_at reads:
/// the count of distinct strings, each as its byte count and its bytes packed
/// into little-endian words, then the count of placements, each as its bit
/// offset and the index of its string.
llvm::SmallVector<uint64_t>
encodeStringDefaults(llvm::ArrayRef<StringDefault> defaults);

/// Reject stored layout encodings from a different target before either
/// execution backend consumes their physical offsets.
mlir::LogicalResult verifyNativeStorageLayouts(mlir::Operation *root,
                                               const llvm::DataLayout &layout);

} // namespace talos::analysis
#endif
