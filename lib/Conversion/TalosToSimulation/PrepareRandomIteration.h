//===- PrepareRandomIteration.h - Frozen iterative constraints -*- C++ -*-===//

#ifndef TALOS_LIB_CONVERSION_TALOSTOSIMULATION_PREPARERANDOMITERATION_H
#define TALOS_LIB_CONVERSION_TALOSTOSIMULATION_PREPARERANDOMITERATION_H

#include "mlir/IR/Builders.h"
#include "llvm/ADT/APSInt.h"
#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/DenseMap.h"

#include <optional>

namespace talos::simlowering {

/// Bit width of the signed values of the constant and bound evaluators below,
/// wide enough for exact sums, products, and quotients of 64-bit values.
inline constexpr unsigned randomConstantWidth = 130;

/// Evaluate an integral constraint operand built from constants, constant
/// symbols, and +, -, *, /, %. The exact value is the SystemVerilog value
/// only when every subexpression is representable in its own type, so any
/// other operand, including one that wraps, has no value.
std::optional<llvm::APSInt> evaluateRandomConstantOperand(
    mlir::Operation *expression,
    llvm::function_ref<std::optional<llvm::StringRef>(mlir::Operation *)>
        referencedConstant);

/// An operand that reads a constant symbol gives its spelling.
using ReferencedConstant =
    llvm::function_ref<std::optional<llvm::StringRef>(mlir::Operation *)>;

/// The value of a real constraint operand built from constants, constant
/// symbols, conversions, and +, -, *, /, rounded like the operand.
std::optional<double>
evaluateRealConstant(mlir::Operation *expression,
                     ReferencedConstant referencedConstant);

/// The operand inside the conversions of `expression` that preserve its
/// value: to a type at least as wide of the same signedness, or strictly
/// wider and signed. A `nonnegative` operand also keeps its value through a
/// conversion to an unsigned type at least as wide.
mlir::Operation *peelValuePreservingConversions(mlir::Operation *expression,
                                                bool nonnegative = false);

/// The largest value of an integral operand, recognized by `isBounded`, that
/// the hard constraints in `constraint` permit by comparing it with operands
/// whose largest values `upperBound` knows, if they bound it. `isBounded`
/// sees the compared operand, including any conversion of it.
std::optional<llvm::APSInt> getRandomUpperBound(
    mlir::Operation *constraint,
    llvm::function_ref<bool(mlir::Operation *)> isBounded,
    llvm::function_ref<std::optional<llvm::APSInt>(mlir::Operation *)>
        upperBound);

/// The analogous lower bound, using the smallest values of compared operands.
std::optional<llvm::APSInt> getRandomLowerBound(
    mlir::Operation *constraint,
    llvm::function_ref<bool(mlir::Operation *)> isBounded,
    llvm::function_ref<std::optional<llvm::APSInt>(mlir::Operation *)>
        lowerBound);

struct RandomIntegralBounds {
  llvm::APSInt lower;
  llvm::APSInt upper;
  /// X/Z payloads can escape the known-value interval when consumed by a
  /// two-state conversion, including after arithmetic or conditional merges.
  bool mayBeUnknown = false;
};

/// Conservatively bound a typed integral expression of at most 64 bits.
/// Arithmetic uses widened mathematical intervals; possible wrapping or an
/// unsupported operator falls back to the complete result-type interval.
/// Unknown constants and division by a possibly zero operand are not bounded.
std::optional<RandomIntegralBounds> evaluateRandomOperandBounds(
    mlir::Operation *expression,
    llvm::function_ref<std::optional<RandomIntegralBounds>(mlir::Operation *)>
        namedValueBounds,
    llvm::function_ref<std::optional<llvm::StringRef>(mlir::Operation *)>
        referencedConstant);

/// Most constraint instances one randomize plan expands from a static
/// foreach, and most leading elements it solves for one random dynamic array
/// or queue.
inline constexpr uint64_t maxRandomContainerShadowElements = 256;

/// The leading elements of a random dynamic array or queue, solved as one
/// fixed array.
struct RandomContainerShadow {
  /// Number of shadowed leading elements.
  uint64_t count;
  /// A size() call on the container, cloned into each validity condition.
  mlir::Operation *sizeCall;
};

/// Expand the constraints that read the container references in `shadows`.
///
/// Each array reduction method (IEEE 1800-2023 18.5.7.2) becomes its operator
/// joining an expression per shadowed element, where an element at or beyond
/// size() contributes the operator's identity.
///
/// IEEE 1800-2023 18.5.7.1 iterates a foreach constraint over the current
/// elements of a dynamic array or queue and leaves invalid indices to the
/// user. For each container reference in `shadows`, a foreach becomes a
/// static iteration over the shadowed elements, each body guarded by its
/// index being below size(); a uniqueness group (18.5.4) includes only the
/// elements below size(); and each constraint that an element decides also
/// requires, or for a soft constraint prefers, that the index is below
/// size().
mlir::LogicalResult expandRandomContainerShadows(
    llvm::MutableArrayRef<mlir::Operation *> roots,
    const llvm::DenseMap<mlir::Operation *, RandomContainerShadow> &shadows,
    mlir::Builder &builder);

/// Require that a random index, one in which `isRandomRead` holds for some
/// node, selects an element that its fixed unpacked array has, wherever the
/// element decides a constraint. The language leaves open whether a solution
/// may use an invalid index. As with a dynamic array or queue, whose elements
/// expandRandomContainerShadows guards, none does.
mlir::LogicalResult guardRandomArrayIndices(
    llvm::MutableArrayRef<mlir::Operation *> roots,
    llvm::function_ref<bool(mlir::Operation *)> isShadowReference,
    llvm::function_ref<bool(mlir::Operation *)> isRandomRead,
    mlir::Builder &builder);

/// Expand fixed foreach dimensions in declaration order before constraint
/// dependency analysis. Each iterator becomes a typed constant in its cloned
/// body; omitted dimensions do not iterate. Runtime dimensions remain intact.
mlir::LogicalResult expandStaticRandomForeachConstraints(
    llvm::MutableArrayRef<mlir::Operation *> roots, mlir::Builder &builder);

/// Whether `method` is an array reduction method of IEEE 1800-2023 7.12.3.
bool isRandomArrayReductionMethod(llvm::StringRef method);

/// IEEE 1800-2023 18.5.7.2: replace each array reduction method over a fixed
/// unpacked array with its operator joining an expression per element, in the
/// type of the method's result. Other containers remain intact.
mlir::LogicalResult expandStaticRandomArrayReductions(
    llvm::MutableArrayRef<mlir::Operation *> roots, mlir::Builder &builder);

/// Replace fixed unpacked array and slice operands of unique constraints with
/// their leaf selections. Singular operands remain singular; duplicate leaves
/// retain their identity and consequently make the constraint unsatisfiable.
mlir::LogicalResult expandStaticRandomUniquenessConstraints(
    llvm::MutableArrayRef<mlir::Operation *> roots, mlir::Builder &builder);

/// Replace each `$` that bounds a range of a distribution by the lowest or
/// highest value of its expression (IEEE 1800-2023 6.20.7, 18.5.3).
void resolveUnboundedDistBounds(llvm::ArrayRef<mlir::Operation *> roots,
                                mlir::Builder &builder);

/// Replace each tolerance range [A +/- B] or [A +%- B] of an inside set or a
/// distribution by the ordinary range of its bounds in ascending order. The
/// bounds have the type of A, to which the tolerance is truncated (11.4.13).
mlir::LogicalResult
expandRandomToleranceRanges(llvm::ArrayRef<mlir::Operation *> roots,
                            mlir::Builder &builder);

/// Descend through fixed unpacked array members of an inside set until each
/// member is singular (11.4.13). Preserve declared coordinates and expression
/// types; ordinary membership lowering supplies the comparison context.
mlir::LogicalResult expandStaticRandomInsideExpressions(
    llvm::MutableArrayRef<mlir::Operation *> roots, mlir::Builder &builder);

/// After foreach expansion, replace each read of a shadowed container at a
/// constant index outside its shadow by the element's default value. No
/// permitted size keeps that element, so the read is invalid and its
/// validity condition makes any constraint created over it unsatisfiable;
/// the value itself is unobservable and must not be an evaluation error.
void replaceInvalidRandomContainerReads(
    llvm::MutableArrayRef<mlir::Operation *> roots,
    llvm::function_ref<bool(mlir::Operation *)> isShadowReference,
    llvm::function_ref<std::optional<llvm::APSInt>(mlir::Operation *)> evaluate,
    mlir::Builder &builder);

/// Replace the constraints that need a random variable but name one for whose
/// read `isInvalid` holds: a distribution by a comparison, whose evaluation is
/// the same error, and disable soft by nothing.
void replaceInvalidVariableUses(
    mlir::Operation *root,
    llvm::function_ref<bool(mlir::Operation *)> isInvalid,
    mlir::Builder &builder);

/// Whether the path of a member access selects an element at a constant index
/// that a fixed array does not have. The read is an evaluation error.
bool selectsMissingElement(
    mlir::Operation *member,
    llvm::function_ref<std::optional<llvm::APSInt>(mlir::Operation *)>
        evaluate);

/// Replace each read of a random member through an element of an array of
/// random objects at a state index, as in m[k].v, by a conditional expression
/// that selects among the elements, so that every read names one object. An
/// index out of range reads an element that the array does not have.
mlir::LogicalResult expandRandomObjectSelections(
    mlir::Operation *root,
    llvm::function_ref<bool(mlir::Operation *)> isObjectArray,
    llvm::function_ref<bool(mlir::Operation *)> isRandomMember,
    llvm::function_ref<bool(mlir::Operation *)> isRandomRead,
    llvm::function_ref<std::optional<llvm::APSInt>(mlir::Operation *)> evaluate,
    mlir::Builder &builder);

/// Replace `read`, which reads a variable through the class handle expression
/// of the member access `member`, by a selection among the random objects at
/// `paths` with the index of the one that the handle names. Each arm reads the
/// random variable of one object, and the last one, for a handle that names
/// none of them, reads a state variable. `createObject` creates an expression
/// for the object at an index.
void selectRandomObject(
    mlir::Operation *read, mlir::Operation *member,
    llvm::ArrayRef<mlir::ArrayAttr> paths,
    llvm::function_ref<mlir::Operation *(size_t)> createObject,
    mlir::Builder &builder);

/// Replace each distribution of a real value in `roots` by one of the index of
/// the item that contains the value. The solver weights integral values only,
/// and spreads a real value evenly over the item that it selects. The items
/// must be constants that do not overlap. One that no value can equal gets a
/// warning, unless its location is in `warnedItems` already.
mlir::LogicalResult indexRealDistributions(
    llvm::ArrayRef<mlir::Operation *> roots,
    llvm::function_ref<std::optional<llvm::StringRef>(mlir::Operation *)>
        referencedConstant,
    llvm::DenseSet<mlir::Location> &warnedItems, mlir::Builder &builder);

/// Whether `expression` calls one of $bits, $size, $left, $right, $low, $high,
/// $increment, $dimensions and $unpacked_dimensions.
bool isConstraintQuery(mlir::Operation *expression);

/// Resolve the queries of types and arrays in the constraint `root`, such as
/// $bits(T) and $size(a). One with a fixed answer becomes that value, and one
/// about the size of a dynamic array, queue or associative array becomes an
/// expression of its size() method. Others are left for a later error.
mlir::LogicalResult resolveConstraintQueries(mlir::Operation *root,
                                             mlir::Builder &builder);

} // namespace talos::simlowering

#endif
