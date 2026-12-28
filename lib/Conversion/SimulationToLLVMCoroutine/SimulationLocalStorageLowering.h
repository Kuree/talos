//===- SimulationLocalStorageLowering.h -------------------------*- C++ -*-===//

#ifndef TALOS_CONVERSION_SIMULATIONLOCALSTORAGELOWERING_H
#define TALOS_CONVERSION_SIMULATIONLOCALSTORAGELOWERING_H

#include "PackedStorageLayout.h"
#include "mlir/IR/Location.h"
#include "mlir/IR/Value.h"
#include "mlir/IR/ValueRange.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SmallVector.h"

namespace llvm {
class DataLayout;
}
namespace mlir {
class ConversionPatternRewriter;
class ModuleOp;
class RewritePatternSet;
class TypeConverter;
} // namespace mlir
namespace talos::analysis {
class LocalStorageAnalysis;
} // namespace talos::analysis
namespace talos::sim {
class SimFuncOp;
class SimRefLoadOp;
} // namespace talos::sim
namespace talos::detail {

/// The widest storage plane an unpacked aggregate may occupy as one LLVM
/// integer. From this width on the native lowering has no scalar form either
/// (lowerWideNativeBitwiseIntegers), and one instruction on the value costs
/// instruction selection as many nodes as it has words.
constexpr unsigned maximumScalarAggregateBits = 4096;

/// Whether an activation can always keep a plane buffer on its stack.
inline bool fitsStackBuffer(uint64_t bytes) { return bytes <= 16384; }

/// Whether values of `type` are unpacked aggregates with a plane wider than
/// that bound.
bool isWideAggregate(mlir::Type type);

/// Rematerialize the wide constants of `module` where they are used, so that
/// each one fills the storage of a single consumer.
void localizeWideAggregateConstants(mlir::ModuleOp module);

/// Per-conversion storage plan. Local reference values lower to bit offsets;
/// the closed-use proof supplies their stack base without a runtime handle.
class LocalStorageLowering {
public:
  struct Slot {
    mlir::Value value;
    mlir::Value unknown;
    unsigned storageWidth;
    bool nativeLayout;
  };
  struct Layout {
    mlir::Type type;
    uint64_t bytes;
    unsigned alignment;
    llvm::SmallVector<uint64_t> elementOffsets;
  };
  LocalStorageLowering(llvm::ArrayRef<mlir::Operation *> functions,
                       const llvm::DataLayout &dataLayout,
                       const llvm::DenseSet<mlir::Value> &byteAddressableState);
  bool isWholeAllocation(mlir::Value reference) const {
    return wholeAllocations.contains(reference);
  }
  /// A complete native element owns its allocation padding. Packed field
  /// views and references crossing unpacked elements do not have this proof.
  bool isNativeObject(mlir::Value reference) const {
    return nativeObjects.contains(reference);
  }
  bool isMemoryValue(mlir::Value value) const {
    return memoryValues.contains(value);
  }
  bool canBorrowMemory(mlir::Value value) const {
    return borrowedValues.contains(value);
  }
  /// Whether a memory value's source reference may name no storage, in which
  /// case it reads the default of its type (IEEE 1800-2023 7.4.5).
  bool mayReadNoStorage(mlir::Value value) const {
    return guardedReads.contains(value);
  }
  /// Whether the operation that builds a new aggregate from this memory value
  /// may change the value's own buffer.
  bool continuesInPlace(mlir::Value value) const {
    return continuedValues.contains(value);
  }
  bool usesNativeMemoryLayout(mlir::Value value) const {
    return nativeMemoryValues.contains(value);
  }
  void addValueConversions(mlir::TypeConverter &converter) const;
  /// Refuses an aggregate value of `function` that is not in memory and is
  /// wider than an integer type can be: its type would wrap to a smaller one.
  mlir::LogicalResult verifyIntegerAggregates(mlir::Operation *function) const;
  const Layout &getLayout(mlir::Type type) const {
    return layouts.find(type)->second;
  }
  uint64_t getElementOffset(mlir::Value reference, mlir::Type type,
                            unsigned index) const;
  uint64_t getArrayStride(mlir::Value reference) const;
  std::optional<PackedAccessUnit> getAccessUnit(mlir::Value reference) const {
    auto found = accessUnits.find(reference);
    return found == accessUnits.end() ? std::nullopt
                                      : std::optional(found->second);
  }

  const Slot *lookup(mlir::Value reference) const {
    auto found = references.find(reference);
    return found == references.end() ? nullptr : &slots[found->second];
  }

private:
  /// Adds to `reads` the wide loads that may use their variable in place.
  void planWideAggregates(sim::SimFuncOp function,
                          const analysis::LocalStorageAnalysis &analysis,
                          const llvm::DenseSet<mlir::Value> &knownReferences,
                          bool suspends,
                          llvm::SmallVectorImpl<sim::SimRefLoadOp> &reads);
  void planContinuedAggregates(sim::SimFuncOp function);

  llvm::DenseSet<mlir::Value> wholeAllocations;
  llvm::DenseSet<mlir::Value> nativeObjects;
  llvm::DenseSet<mlir::Value> memoryValues;
  llvm::DenseSet<mlir::Value> borrowedValues;
  llvm::DenseSet<mlir::Value> nativeMemoryValues;
  llvm::DenseSet<mlir::Value> guardedReads;
  llvm::DenseSet<mlir::Value> continuedValues;
  llvm::DenseMap<mlir::Type, Layout> layouts;
  llvm::DenseMap<mlir::Value, unsigned> references;
  llvm::DenseMap<mlir::Value, PackedAccessUnit> accessUnits;
  llvm::SmallVector<Slot> slots;
};

void populateLocalStorageConversionPatterns(mlir::RewritePatternSet &patterns,
                                            mlir::TypeConverter &converter,
                                            const LocalStorageLowering &locals);

/// The operation after which nothing reads the memory of the aggregate
/// `value`, or null when its uses do not end in the block that defines it.
mlir::Operation *getLastMemoryUser(mlir::Value value);
/// A buffer of `bytes` bytes for one storage plane, used no later than by
/// `lastUser`. A large one is on the heap when `lastUser` is known.
mlir::Value allocatePlaneBuffer(mlir::ConversionPatternRewriter &rewriter,
                                mlir::Location location, uint64_t bytes,
                                mlir::Operation *lastUser);
/// Store the default value of `type` in its storage planes; `unknown` is null
/// for a two-state type.
void storeDefaultPlanes(mlir::ConversionPatternRewriter &rewriter,
                        mlir::Location location, mlir::Type type,
                        mlir::Value value, mlir::Value unknown);
/// Whether the memory value that `operation` yields is a part of its operand's
/// memory.
bool isPartInPlace(mlir::Operation *operation);
/// Buffers for the storage planes of `value`.
mlir::SmallVector<mlir::Value>
allocateAggregate(mlir::ConversionPatternRewriter &rewriter, mlir::Value value);
/// The buffers of `result`, which starts as a copy of `input`.
mlir::SmallVector<mlir::Value>
continueAggregate(mlir::ConversionPatternRewriter &rewriter,
                  const LocalStorageLowering &locals, mlir::Value input,
                  mlir::ValueRange planes, mlir::Value result);
/// Buffers for `result`, which a runtime call fills, with zeros in the value
/// plane and `unknown` in each byte of the unknown plane. Empty, for storage
/// slots of the caller's own, when the result is not in memory.
mlir::SmallVector<mlir::Value>
allocateReadBuffers(mlir::ConversionPatternRewriter &rewriter,
                    const LocalStorageLowering *locals, mlir::Value result,
                    uint8_t unknown);
/// Whether an operation that selects, replaces or joins parts of a wide
/// aggregate can do so in memory.
bool isMemoryPart(mlir::Operation *operation);
void populateWideAggregateConversionPatterns(
    mlir::RewritePatternSet &patterns, mlir::TypeConverter &converter,
    const LocalStorageLowering &locals);
} // namespace talos::detail
#endif
