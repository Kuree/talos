//===- PrepareRandomFunctions.h - Frozen constraint functions -*- C++ -*-===//

#ifndef TALOS_LIB_CONVERSION_TALOSTOSIMULATION_PREPARERANDOMFUNCTIONS_H
#define TALOS_LIB_CONVERSION_TALOSTOSIMULATION_PREPARERANDOMFUNCTIONS_H

#include "Detail.h"
#include "mlir/IR/Builders.h"
#include "talos/Dialect/Talos/TalosOps.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/STLFunctionalExtras.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringMap.h"

#include <optional>

namespace talos::simlowering {

struct RandomConstraintPath {
  unsigned property;
  uint64_t offset;
  unsigned width;
  bool precise;
  bool isState;
  // The selection reaches out of a two-state vector. The path names the bits
  // that exist, so that its width is not that of the selection.
  bool isPartial = false;
};

/// Logical bit-stream width of packed integral values and fixed unpacked
/// arrays of those values. Non-integral leaves require a different solver.
std::optional<unsigned> getIntegralRandomWidth(mlir::Type type);

/// Width of a property's sampling coordinates. IEEE properties use numeric
/// ranks; their expression types and stored values retain IEEE precision.
std::optional<unsigned> getRandomPropertyWidth(mlir::Type type);

struct RandomSelectionLayout {
  int64_t left;
  int64_t right;
  unsigned elementWidth;
};

/// Fixed storage coordinates and one element's sampling width. Integral
/// leaves use logical bits; IEEE leaves use numeric-coordinate bits.
std::optional<RandomSelectionLayout>
getRandomSelectionLayout(mlir::Operation *source);

struct RandomSelectionWindow {
  RandomSelectionLayout source;
  unsigned width;
  unsigned lowAdjustment;
  int64_t first;
  int64_t last;

  /// An empty interval represents a selection with no fully valid address.
  std::optional<uint64_t> offset(int64_t index) const;
};

/// Finite element or indexed-range storage selection. Bounds describe valid
/// source index values, while offsets and widths use sampling coordinates.
std::optional<RandomSelectionWindow>
getRandomSelectionWindow(mlir::Operation *selection);

/// The IEEE scalar leaf of a real property or fixed unpacked real array.
mlir::FloatType getRandomRealElementType(mlir::Type type);

/// Where an object holds the handle of a random object that it contains: a
/// class field, or one element of a field that is a fixed-size array (18.4).
struct RandomObjectSlot {
  mlir::FlatSymbolRefAttr field;
  sim::RandomArrayElementAttr element{};

  RandomObjectSlot() = default;
  RandomObjectSlot(mlir::FlatSymbolRefAttr field,
                   sim::RandomArrayElementAttr element = {})
      : field(field), element(element) {}
  explicit RandomObjectSlot(sim::RandomObjectStepAttr step)
      : field(step.getField()), element(step.getElement()) {}
  explicit RandomObjectSlot(sim::RandomNestedObjectAttr object)
      : field(object.getField()), element(object.getElement()) {}
  explicit operator bool() const { return static_cast<bool>(field); }
  bool operator==(const RandomObjectSlot &other) const {
    return field == other.field && element == other.element;
  }
  bool operator!=(const RandomObjectSlot &other) const {
    return !(*this == other);
  }
  /// Append what identifies the slot in the path of an object.
  void appendTo(llvm::SmallVectorImpl<mlir::Attribute> &path) const {
    path.push_back(field);
    if (element)
      path.push_back(element);
  }
};

/// The slots of a field of type `type`, in the order of a foreach loop: one
/// if it is a class handle, one per element if it is a fixed-size array of
/// class handles, and none otherwise.
llvm::SmallVector<RandomObjectSlot>
getRandomObjectSlots(mlir::FlatSymbolRefAttr field, mlir::Type type);

/// The element of the array of class handles `type` at the declared `indices`,
/// one per dimension, or null if it has none there.
sim::RandomArrayElementAttr
getRandomArrayElement(mlir::Type type, llvm::ArrayRef<int64_t> indices);

struct FixedRandomArrayLayout {
  unsigned elementWidth;
  unsigned elementCount;
};

/// The mode inventory follows scalar leaves in logical bit-stream order.
/// Real leaves use their numeric-coordinate width.
std::optional<FixedRandomArrayLayout>
getFixedRandomArrayLayout(mlir::Type type);

/// Preserve fixed unpacked dimensions while replacing each integral leaf by
/// one cyclic history value. Scalars have one history of stateType.
mlir::Type getRandomCyclicStateType(mlir::Type type, mlir::Type stateType);

struct QualifiedRandomMember {
  // Declaration-order indices into the root unpacked structure.
  llvm::SmallVector<int64_t> path;
  mlir::Type semanticType;
  mlir::Type type;
  bool isRandC;
};

/// IEEE 1800-2023 18.4 randomizes only members whose declarations carry a
/// rand/randc qualifier. Ordinary members need no integral representation.
mlir::FailureOr<llvm::SmallVector<QualifiedRandomMember>>
collectQualifiedRandomStructMembers(mlir::Type type, mlir::Location location,
                                    mlir::Operation *scope);

mlir::FailureOr<std::optional<RandomConstraintPath>> getRandomConstraintPath(
    mlir::Operation *expression, llvm::ArrayRef<uint64_t> propertyWidths,
    llvm::function_ref<std::optional<unsigned>(mlir::Operation *)>
        propertyForExpression);

/// Preserve source dependencies before function expansion or simplification.
/// Function-order records retain their owning constraint atom's postorder
/// index in the root; function expansion preserves these constraint nodes.
mlir::LogicalResult freezeRandomConstraintPriorityInputs(
    mlir::Operation *root, llvm::ArrayRef<uint64_t> propertyOffsets,
    uint64_t totalWidth, mlir::Builder &builder,
    llvm::function_ref<
        mlir::FailureOr<std::optional<RandomConstraintPath>>(mlir::Operation *)>
        getPath,
    llvm::function_ref<mlir::Operation *(mlir::Type, unsigned)>
        getStructureField,
    bool hasFunctionCalls);

struct RandomConstraintCallTarget {
  ir::SVSubroutineSymbolOp declaration;
  /// Methods that can run for an explicit receiver outside the solve object.
  /// A call with this inventory must preserve its receiver during lowering.
  llvm::SmallVector<ir::SVSubroutineSymbolOp, 2> receiverMethods;
};

/// Expand validated pure expression calls. Actual arguments remain constraint
/// variables; non-argument random reads introduced by a body become state.
/// Eligible automatic value calls retain their ordinary body when expansion
/// is unavailable or it contains other user calls. Random argument inventories
/// schedule native calls between independent constraint-priority stages.
mlir::LogicalResult expandRandomConstraintFunctions(
    llvm::MutableArrayRef<mlir::Operation *> roots,
    const llvm::StringMap<mlir::Operation *> &symbols, mlir::Builder &builder,
    const llvm::DenseMap<mlir::Operation *, unsigned> &randomIndices,
    llvm::function_ref<bool(ir::SVCallExpressionOp)> isAdmittedCall,
    llvm::function_ref<
        mlir::FailureOr<RandomConstraintCallTarget>(ir::SVCallExpressionOp)>
        resolveFunction,
    llvm::DenseSet<mlir::Location> &warnedDistributionItems,
    llvm::function_ref<void(mlir::Operation *)> enterRoot = nullptr);

} // namespace talos::simlowering

#endif
