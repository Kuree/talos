//===- Detail.h - Shared semantic-to-simulation lowering helpers -*- C++ -*===//
//
// Helpers shared by the four passes that lower elaborated `talos.sv`
// semantic IR to executable `simulation` SSA. Nothing here is part of the
// public conversion interface.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_LIB_CONVERSION_TALOSTOSIMULATION_DETAIL_H
#define TALOS_LIB_CONVERSION_TALOSTOSIMULATION_DETAIL_H

#include "SemanticTypeIndex.h"

#include "talos/Analysis/SimulationAnalysis.h"
#include "talos/Conversion/TalosToSimulation.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Talos/TalosOps.h"

#include "mlir/IR/Builders.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/Location.h"
#include "mlir/IR/Operation.h"
#include "mlir/Support/LLVM.h"

#include "llvm/ADT/APInt.h"
#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallVector.h"

#include <algorithm>
#include <cstdint>
#include <optional>

namespace talos::simlowering {

/// Compare the frozen event, edge, qualifier and receiver of direct clocks.
bool areEquivalentDirectClocks(mlir::Operation *left, mlir::Operation *right);

namespace sim = ::talos::sim;
namespace semantic = ::talos::ir;

/// Frontend mark of a name that local:: qualifies in an inline constraint.
inline constexpr ::mlir::StringLiteral localScopeAttrName = "local_scope";

/// Mark of a name in an inline constraint that stands for the object that
/// randomize() is called on. The frontend sets it on `this`.
inline constexpr ::mlir::StringLiteral randomizedObjectAttrName =
    "randomized_object";

/// Mark of a member access in a constraint whose receiver has been compared
/// with the random objects of the call: the path of the object that it is equal
/// to, or a unit attribute when it is none of them.
inline constexpr ::mlir::StringLiteral comparedObjectAttrName =
    "compared_object";

inline constexpr ::mlir::StringLiteral readMemEnumKeyValuesAttrName =
    "readmem_enum_key_values";
inline constexpr ::mlir::StringLiteral readMemEnumElementValuesAttrName =
    "readmem_enum_element_values";
/// Value elaboration folded an expression to, carried over by the frontend.
/// Written by the Slang importer, so the spelling is fixed there as well.
inline constexpr ::mlir::StringLiteral foldedConstantAttrName =
    "folded_constant";
/// Elaboration value for constant operands. It can differ from the value
/// computed when the expression executes.
/// The two-state importer writes it, so the spelling is fixed there as well.
inline constexpr ::mlir::StringLiteral elaboratedConstantAttrName =
    "elaborated_constant";
/// Mark on a constant select index whose call can be observed at run time.
/// Lowering uses its folded constant for the selected bit or element and still
/// evaluates the index expression in place for its effects and sensitivity
/// (IEEE 1800-2023 11.3.5, 11.5.3).
inline constexpr ::mlir::StringLiteral observableIndexCallAttrName =
    "observable_index_call";
/// Mark of a conversion of a signed operand to the unsigned type of the
/// expression around it, which extends the operand with zeros (IEEE 1800-2023
/// 11.8.2). Written by the Slang importer, so the spelling is fixed there as
/// well.
inline constexpr ::mlir::StringLiteral zeroExtendsAttrName = "zero_extends";
/// Finest precision any timeprecision, timeunit or `timescale in the source
/// declares, carried on the semantic root. Written by the Slang importer, so
/// the spelling is fixed there as well.
inline constexpr ::mlir::StringLiteral declaredTimePrecisionAttrName =
    "declared_time_precision_fs";
/// A virtual modport expression keeps its original member access. Its
/// children are the receiver and the expression in that instance (25.5.4).
/// Only accesses to actual interface items have a member name.
inline bool isModportAccess(mlir::Operation *op) {
  return mlir::isa<semantic::SVMemberAccessExpressionOp>(op) &&
         op->hasAttr("virtual_interface_modport") &&
         !op->hasAttr("member_name");
}
/// The name of the port that a virtual modport access selects, for messages
/// (25.5.4).
inline constexpr ::mlir::StringLiteral modportPortNameAttrName =
    "modport_port_name";
/// Source array-query order when typedef expansion differs from storage
/// nesting (IEEE 1800-2017 20.7).
inline constexpr ::mlir::StringLiteral arrayQueryDimensionsAttrName =
    "talos.array_query_dimensions";
/// Identity a type reference shares with every reference to a matching type
/// (IEEE 1800-2017 6.22.1). Written by the Slang importer, so the spelling is
/// fixed there as well.
inline constexpr ::mlir::StringLiteral typeReferenceIdentityAttrName =
    "type_reference_identity";
/// Ordered post-validation user-defined primitive declaration data.  The
/// frontend stores this dictionary under the unqualified semantic spelling;
/// preparation carries it on the isolated executable unit under the Simulation
/// spelling until unit lowering consumes it.
inline constexpr ::mlir::StringLiteral udpSemanticMetadataAttrName =
    "udp_metadata";
inline constexpr auto observerEventPrimaryAttrName =
    ::talos::schedule::Field::EventPrimary;
/// Unit lowering is a parallel nested-function pipeline. Observer users mark
/// their own function and the following serial design pass propagates these
/// requests to the shared evaluator without cross-function mutation.
inline constexpr auto concurrentCancelObserverRequestAttrName =
    ::talos::schedule::Field::ConcurrentCancelObserverRequest;
inline constexpr auto concurrentAbortObserverRequestAttrName =
    ::talos::schedule::Field::ConcurrentAbortObserverRequest;

/// The frozen direction of a semantic formal argument.
inline sim::FormalDirection
getFormalDirection(semantic::SVArgumentDirection direction) {
  switch (direction) {
  case semantic::SVArgumentDirection::In:
    return sim::FormalDirection::In;
  case semantic::SVArgumentDirection::Out:
    return sim::FormalDirection::Out;
  case semantic::SVArgumentDirection::InOut:
    return sim::FormalDirection::InOut;
  case semantic::SVArgumentDirection::Ref:
    return sim::FormalDirection::Ref;
  }
  llvm_unreachable("unknown argument direction");
}

/// Total, side-effect-free integral system functions encoded by the random
/// program. Unlike user functions, these do not introduce implicit solve
/// priority (IEEE 1800-2023 18.5.11).
inline bool isIntegralRandomSystemFunction(::llvm::StringRef name) {
  return name == "$signed" || name == "$unsigned" || name == "$clog2" ||
         name == "$countbits" || name == "$countones" || name == "$onehot" ||
         name == "$onehot0" || name == "$isunknown";
}

inline bool isRealRandomSystemFunction(::llvm::StringRef name) {
  return name == "$itor" || name == "$rtoi" || name == "$bitstoreal" ||
         name == "$realtobits" || name == "$bitstoshortreal" ||
         name == "$shortrealtobits";
}

inline bool isRandomConstraintSystemFunction(::llvm::StringRef name) {
  return isIntegralRandomSystemFunction(name) ||
         isRealRandomSystemFunction(name);
}

/// A built-in method that only reads the size, a key or the length of an array
/// or string. In a constraint, one of a state variable is state itself.
inline bool isContainerQueryMethod(semantic::SVCallExpressionOp call) {
  ::llvm::StringRef name = call.getCalleeName();
  return call.getIsBuiltinMethod() &&
         (name == "size" || name == "num" || name == "exists" || name == "len");
}

/// Result representation frozen by prepare for computed timing observers.
/// Keep this strongly typed at both ends of the private pass boundary so a
/// malformed integer attribute cannot silently select value semantics.
enum class ObserverResult : uint32_t {
  None,
  Value,
  Truth,
  Event,
  NetDelay,
  /// Whether the value differs from the displayed one, which it is given.
  Differs,
  /// A bit that flips when the value changes. The evaluator keeps the bit and
  /// the latest value in two variables that it is given.
  Flips,
};

/// Whether a fixed array is compared without a loop: it is short, or all of its
/// elements together have few members.
bool comparesInline(sim::UnpackedArrayType type);

/// The path that binds the displayed value in such an evaluator.
inline constexpr ::llvm::StringLiteral displayedValuePath = "$displayed";

/// The paths that bind the variables of a `Flips` evaluator.
inline constexpr ::llvm::StringLiteral latestValuePath = "$latest";
inline constexpr ::llvm::StringLiteral flippedBitPath = "$flipped";
/// The type of that binding: a container or immutable string is given as it is,
/// and any other value as the one element of a dynamic array.
inline ::mlir::Type getDisplayedValueType(::mlir::Type type) {
  return ::mlir::isa<sim::DynamicArrayType, sim::QueueType,
                     sim::AssocArrayType, sim::StringType>(type)
             ? type
             : ::mlir::Type(
                   sim::DynamicArrayType::get(type.getContext(), type));
}

inline bool isSampledValueFunction(::llvm::StringRef name) {
  return name == "$sampled" || name == "$past" || name == "$rose" ||
         name == "$fell" || name == "$stable" || name == "$changed";
}

inline bool isGlobalPastSampledFunction(::llvm::StringRef name) {
  return name == "$past_gclk" || name == "$rose_gclk" || name == "$fell_gclk" ||
         name == "$stable_gclk" || name == "$changed_gclk";
}

inline bool isGlobalFutureSampledFunction(::llvm::StringRef name) {
  return name == "$future_gclk" || name == "$rising_gclk" ||
         name == "$falling_gclk" || name == "$steady_gclk" ||
         name == "$changing_gclk";
}

inline bool isGlobalSampledFunction(::llvm::StringRef name) {
  return isGlobalPastSampledFunction(name) ||
         isGlobalFutureSampledFunction(name);
}

/// Frozen descriptor for an ordinary (non-virtual) clocking-block event.
/// The frontend retains the clocking-block symbol as the expression's normal
/// reference and records the statically resolved event signal separately so
/// preparation can capture the signal without reopening Slang's AST.
inline constexpr ::mlir::StringLiteral clockingBlockEventAttrName =
    "clocking_block_event";

/// A global sampled-value call also carries the clock descriptor, but it
/// denotes a value. Its changes are events in their own right (IEEE
/// 1800-2023 16.9.4, 9.4.2).
inline bool denotesClockingEvent(::mlir::Operation *op) {
  if (!op->hasAttr(clockingBlockEventAttrName))
    return false;
  auto call = ::mlir::dyn_cast<semantic::SVCallExpressionOp>(op);
  return !call || !isGlobalSampledFunction(call.getCalleeName());
}

inline constexpr ::mlir::StringLiteral clockingEventEdgeAttrName =
    "clocking_event_edge";
inline constexpr ::mlir::StringLiteral clockingEventHasIffAttrName =
    "clocking_event_has_iff";
inline constexpr ::mlir::StringLiteral clockingEventPathAttrName =
    "clocking_event_path";
inline constexpr ::mlir::StringLiteral clockingEventSymbolAttrName =
    "clocking_event_symbol";
inline constexpr ::mlir::StringLiteral clockingEventRawEdgeAttrName =
    "clocking_event_raw_edge";
inline constexpr ::mlir::StringLiteral clockingEventRawBitAttrName =
    "clocking_event_raw_bit";
inline constexpr ::mlir::StringLiteral clockingEventRawElementsAttrName =
    "clocking_event_raw_elements";
inline constexpr ::mlir::StringLiteral clockingEventRawPathAttrName =
    "clocking_event_raw_path";
inline constexpr ::mlir::StringLiteral clockingEventRawSymbolAttrName =
    "clocking_event_raw_symbol";
/// Marks a clocking block whose event needs a private named-event descriptor
/// driven by one shared monitor (for example, an event list or computed event
/// expression).
inline constexpr ::mlir::StringLiteral clockingEventListAttrName =
    "clocking_event_list";
inline constexpr ::mlir::StringLiteral clockingEventMonitorRequiredAttrName =
    "clocking_event_monitor";
inline constexpr ::mlir::StringLiteral clockingVariableAttrName =
    "clocking_variable";
inline constexpr ::mlir::StringLiteral clockingAccessDirectionAttrName =
    "clocking_access_direction";
/// Preserve the source builtin base and its private payload field while
/// executable user-class inheritance remains a chain of class declarations.
inline constexpr ::mlir::StringLiteral builtinBaseTypeAttrName = "builtin_base";
inline constexpr ::mlir::StringLiteral builtinBaseFieldAttrName =
    "builtin_base_field";
/// Path of the private design storage that mirrors the published sample of a
/// clocking input whose changes are observed (IEEE 1800-2023 14.13, 14.15).
inline std::string getClockingSamplePath(::llvm::StringRef clockVariable) {
  return (clockVariable + ".$sampled").str();
}

/// The storage named by a semantic node, shared by preparation and the
/// helpers that inherit part of the containing unit's bindings.
struct BindingReference {
  ::llvm::StringRef path;
  ::mlir::SymbolRefAttr symbol;
};
/// The path of a variable or net named directly by `op`, which may be null.
std::optional<llvm::StringRef> getStaticNamedPath(::mlir::Operation *op);
std::optional<BindingReference> getBindingReference(::mlir::Operation *node);

/// A clockvar can also name its source, clock and published sample (14.13).
struct ClockingVariablePaths {
  ::mlir::StringAttr source, event, rawEvent;
  std::string sample;
};
ClockingVariablePaths getClockingVariablePaths(::mlir::Operation *node);

/// Freeze the boundary between arming the event and observing changes before
/// cloning the primary into either unit (IEEE 1800-2023 14.15).
void prepareClockingIndices(::mlir::Operation *primary);

/// The nonconstant reads of an event observer lie under root.
/// For a clocking input slice the wait supplies the dynamic indices in
/// selection order, leaving only the input to observe (14.15).
struct ObserverReads {
  ::mlir::Operation *root;
  ::mlir::SmallVector<::mlir::Operation *> indices;
};
ObserverReads getObserverReads(::mlir::Operation *expression);
inline constexpr ::llvm::StringLiteral clockingIndexPrefix = "$clocking_index.";
inline std::string getClockingIndexPath(unsigned ordinal) {
  return (clockingIndexPrefix + ::llvm::Twine(ordinal)).str();
}
/// Name, within its interface, of that storage for an input `clockVariable` of
/// the clocking block `block`, by which a virtual interface handle finds it in
/// the instance it selects (25.9).
inline std::string getClockingSampleMember(::llvm::StringRef block,
                                           ::llvm::StringRef clockVariable) {
  return getClockingSamplePath((block + "." + clockVariable).str());
}
/// Visits the path of each capture that a subroutine called by `call` needs.
/// A call through a virtual interface needs those of every subroutine that the
/// handle can select (IEEE 1800-2023 25.9).
void forEachCalleeCapture(::mlir::Operation *call,
                          ::llvm::function_ref<void(::mlir::StringRef)> visit);
inline constexpr ::mlir::StringLiteral clockingSourcePathAttrName =
    "clocking_source_path";
inline constexpr ::mlir::StringLiteral clockingSourceSymbolAttrName =
    "clocking_source_symbol";
inline constexpr ::mlir::StringLiteral clockingInputSkewEdgeAttrName =
    "clocking_input_skew_edge";
inline constexpr ::mlir::StringLiteral clockingInputSkewEdgeOnlyAttrName =
    "clocking_input_skew_edge_only";
inline constexpr ::mlir::StringLiteral clockingInputSkewOneStepAttrName =
    "clocking_input_skew_one_step";
inline constexpr ::mlir::StringLiteral clockingInputSkewDelayAttrName =
    "clocking_input_skew_delay";
inline constexpr ::mlir::StringLiteral clockingInputSkewDelayIsRealAttrName =
    "clocking_input_skew_delay_is_real";
inline constexpr ::mlir::StringLiteral clockingOutputSkewEdgeAttrName =
    "clocking_output_skew_edge";
inline constexpr ::mlir::StringLiteral clockingOutputSkewEdgeOnlyAttrName =
    "clocking_output_skew_edge_only";
inline constexpr ::mlir::StringLiteral clockingOutputSkewOneStepAttrName =
    "clocking_output_skew_one_step";
inline constexpr ::mlir::StringLiteral clockingOutputSkewDelayAttrName =
    "clocking_output_skew_delay";
inline constexpr ::mlir::StringLiteral clockingOutputSkewDelayIsRealAttrName =
    "clocking_output_skew_delay_is_real";
inline constexpr ::mlir::StringLiteral clockingTimeUnitAttrName =
    "clocking_time_unit_fs";
inline constexpr ::mlir::StringLiteral clockingTimePrecisionAttrName =
    "clocking_time_precision_fs";

inline std::optional<ObserverResult>
parseObserverResult(::mlir::IntegerAttr attribute) {
  if (!attribute)
    return std::nullopt;
  switch (attribute.getValue().getZExtValue()) {
  case static_cast<uint32_t>(ObserverResult::Value):
    return ObserverResult::Value;
  case static_cast<uint32_t>(ObserverResult::Truth):
    return ObserverResult::Truth;
  case static_cast<uint32_t>(ObserverResult::Event):
    return ObserverResult::Event;
  case static_cast<uint32_t>(ObserverResult::NetDelay):
    return ObserverResult::NetDelay;
  case static_cast<uint32_t>(ObserverResult::Differs):
    return ObserverResult::Differs;
  case static_cast<uint32_t>(ObserverResult::Flips):
    return ObserverResult::Flips;
  default:
    return std::nullopt;
  }
}

/// True for any operation in the elaborated semantic dialect.
bool isSemanticOp(::mlir::Operation *op);

/// True for the semantic symbols that become one `simulation.func`.
bool isCodeUnit(::mlir::Operation *op);

/// True for an elaborated design member nested in Slang's synthetic instance
/// used only to describe a parameterized virtual-interface type. Declarations
/// nested in an actual runtime type (for example a class) remain executable.
bool isCompileTimeOnlyInstanceMember(::mlir::Operation *op);

/// What `op` itself decides for isCompileTimeOnlyInstanceMember, for `op` and
/// the operations under it: false for a class or covergroup type, true for a
/// virtual-interface type instance or its body, and nothing for any other
/// operation, which takes its parent's answer.
std::optional<bool> getCompileTimeOnlyDecision(::mlir::Operation *op);

/// Source location of a semantic node, falling back to its MLIR location.
::mlir::Location getSemanticLocation(::mlir::Operation *op);

/// Operations in the first block of an AST node's inventory region.
::mlir::SmallVector<::mlir::Operation *> getChildren(::mlir::Operation *op);

/// Whether a block that holds one assertion stands for the label of that
/// assertion, and not for a `begin : name` block around it.
bool isAssertionLabel(semantic::SVBlockStatementOp block);

/// The clock that flows out of `sequence`, which `clock` flows into (IEEE
/// 1800-2023 16.13.3): that of its end, but parentheses and instances keep
/// theirs.
::mlir::Operation *getSequenceEndClock(::mlir::Operation *sequence,
                                       ::mlir::Operation *clock);

/// Whether an expression is a packed selection or method result applied to a
/// queue, dynamic array, associative array, or string, possibly through
/// unpacked elements in between. IEEE 1800-2023 16.5.1 samples such a value
/// in Preponed, where the state snapshot holds no container contents.
bool readsDynamicContainerValue(::mlir::Operation *expression);
/// Whether `expression` or a subexpression reads a packed value from a
/// dynamic container.
bool readsDynamicContainerValueWithin(::mlir::Operation *expression);
/// Whether the source expression of a clocking input reads what the Preponed
/// state snapshot does not hold: the contents of a dynamic container, or an
/// input of a clocking block, whose value is the sample of its own block. A
/// #1step sample then takes the value that the expression had at the end of the
/// previous time step (IEEE 1800-2023 14.13).
bool readsUnsnapshottedClockingSource(::mlir::Operation *expression);

/// Lossless view of the heterogeneous direct children of a coverage-bin
/// symbol.  The frontend records source roles and transition grouping in
/// attributes because the generic AST region itself has no operand segments.
struct CoverageTransitionRangeChildren {
  ::mlir::SmallVector<::mlir::Operation *> items;
  ::mlir::Operation *repeatFrom = nullptr;
  ::mlir::Operation *repeatTo = nullptr;
  semantic::SVCoverageTransitionRepeatKind repeatKind =
      semantic::SVCoverageTransitionRepeatKind::None;
};

struct CoverageTransitionSetChildren {
  ::mlir::SmallVector<CoverageTransitionRangeChildren> ranges;
};

struct CoverageBinChildren {
  ::mlir::Operation *iff = nullptr;
  ::mlir::Operation *numberOfBins = nullptr;
  ::mlir::Operation *setCoverage = nullptr;
  ::mlir::Operation *with = nullptr;
  ::mlir::Operation *crossSelect = nullptr;
  ::mlir::SmallVector<::mlir::Operation *> values;
  ::mlir::SmallVector<CoverageTransitionSetChildren> transitions;
};

/// Decode and validate the frontend's coverage-bin child inventory.  On
/// failure this emits a diagnostic at the bin and returns failure without a
/// partial view.
::mlir::FailureOr<CoverageBinChildren>
decodeCoverageBinChildren(semantic::SVCoverageBinSymbolOp bin);

/// The value expression, if any, in a net declaration. Delay-control children
/// describe either the declaration assignment or the net itself and are not
/// initializer expressions.
::mlir::SmallVector<::mlir::Operation *>
getNetInitializerExpressions(::mlir::Operation *op);
::mlir::Operation *getRuntimePropagationDelay(::mlir::Operation *op);
::mlir::Operation *getRuntimeNetDelay(::mlir::Operation *op);
/// The scalar type of the bits that a monitor compares for an unpacked array or
/// structure of integral values, including X and Z (IEEE 1800-2023 21.2.3), or
/// null: its storage image, or the bit stream of a structure whose storage is
/// too large for one.
::mlir::Type getComparedBitsType(::mlir::Type type);

/// Whether `type` has a fixed bit layout whose zero and all-ones values are
/// constructible: packed and real values, and unpacked structs and arrays of
/// them.
bool hasFixedBitLayout(::mlir::Type type);

/// Whether an assignment to `target` writes a variable that holds a string, a
/// container or a handle, also where the selected part of it has none. The
/// runtime can't schedule a delayed update of such a variable as bits.
bool writesHandleStorage(::mlir::Operation *target);

/// Literal spelling of an integer node, including constants frozen by the
/// prepare pass after their defining symbol is no longer in scope.
std::optional<::mlir::StringRef>
getConstantSpelling(::mlir::Operation *operation);

/// Source-language constant needed for elaboration-only counts and bounds.
/// In two-state mode this may differ from evaluating the expression at runtime.
///
/// The accessor a client uses decides its --two-state semantics. A structural
/// quantity (bound, count, key, ordinal, history depth, topology index) takes
/// this elaborated spelling: it is fixed at elaboration and X/Z in it is an
/// error. An executable value (condition, label, operand, delay, data) uses
/// getConstantSpelling, which omits Slang's four-state fold under --two-state
/// so the expression is folded again in its runtime domain.
std::optional<::mlir::StringRef>
getElaboratedConstantSpelling(::mlir::Operation *operation);

/// Copy a parameter, enum value or specparam symbol's executable constant and
/// any retained two-state pattern onto an expression that references it.
void copyConstantSymbolValue(::mlir::Operation *reference,
                             ::mlir::Operation *symbol);

/// A wildcard pattern operand at a comparison width under two-state
/// execution: the X/Z bits its source literals spelled (`unknown`, with z/?
/// also set in `value`), and the bits that come from non-constant operands
/// (`dynamic`), which are known at run time.
struct TwoStatePattern {
  ::llvm::APInt value;
  ::llvm::APInt unknown;
  ::llvm::APInt dynamic;
};

/// The retained pattern of a wildcard operand at `width` bits, or no value
/// when the operand spells no X/Z bit.
::mlir::FailureOr<std::optional<TwoStatePattern>>
getTwoStatePattern(::mlir::Operation *operation, unsigned width);

/// Lower a retained wildcard pattern to an integer mask comparison. Returns
/// no value when ordinary expression lowering should handle the comparison.
/// `lowerPattern` yields the pattern operand's run-time value at `value`'s
/// type; it is called, once, only when the pattern has non-constant bits.
::mlir::FailureOr<std::optional<::mlir::Value>> lowerTwoStatePatternComparison(
    ::mlir::OpBuilder &builder, ::mlir::Value value,
    ::mlir::Operation *pattern, sim::CompareKind kind,
    ::llvm::function_ref<::mlir::FailureOr<::mlir::Value>()> lowerPattern);

/// Self-determined width of an unsized based literal whose most significant
/// four-state bit is unknown, or nothing for any other node. IEEE 1800-2017
/// 5.7.1 fills that bit through every wider containing expression instead of
/// padding the literal with zeros, so a widening of such a literal -- and any
/// fold computed from one -- has to follow that rule rather than an ordinary
/// conversion.
std::optional<unsigned>
getUnsizedUnknownFillWidth(::mlir::Operation *operation);

/// Matching-type identity of a type-reference node, or nothing when the node
/// is not a type reference the importer numbered.
std::optional<int64_t> getTypeReferenceIdentity(::mlir::Operation *operation);

/// Fold a pure, already-lowered SSA chain without rewriting its surrounding
/// CFG. This also follows constants frozen from elaborated parameters.
::mlir::Attribute foldConstantValue(::mlir::Value value);
std::optional<bool> foldConstantTruth(::mlir::Value value);

/// Whether an expression denotes stable storage that the scheduler can watch
/// directly, without a computed observer.
bool isAddressableExpression(::mlir::Operation *operation);
/// Whether evaluating `expression` may change something or call what does: it
/// contains an assignment or a call other than of a time function.
bool mayHaveEffect(::mlir::Operation *expression);
/// The member, element and range selects of a value expression, from the
/// outermost to the innermost, and what they select from. A member of a virtual
/// interface is a variable or net of its own and ends the chain.
::mlir::Operation *
getSelectChain(::mlir::Operation *op,
               ::mlir::SmallVectorImpl<::mlir::Operation *> &chain);
/// The operands of these selects whose evaluation may have an effect, in the
/// order of their evaluation.
::mlir::SmallVector<::mlir::Operation *>
getEffectfulSelectors(::mlir::Operation *expression);

bool isIncrementOrDecrement(semantic::SVUnaryOperator kind);
/// Whether an expression is a const cast, whose sampled value is the current
/// value of its operand (IEEE 1800-2023 16.5.1).
bool isConstCast(::mlir::Operation *expression);

/// Return the expression whose LSB is sampled for a frozen Clause 31.7
/// predicate. Implicit context conversions are semantic scaffolding rather
/// than part of the condition grammar and are peeled here so direct handles
/// retain the compact clock-wait path.
::mlir::Operation *getTimingConditionOperand(::mlir::Operation *operation,
                                             int32_t predicate);

/// Whether a semantic endpoint is the unbounded `$` literal, ignoring
/// source-level conversion wrappers.
bool isUnboundedEndpoint(::mlir::Operation *operation);
/// Whether a fixed-size aggregate type holds an event handle.
bool containsEventHandle(::mlir::Type type);
bool containsUnboundedLiteral(::mlir::Operation *operation);

/// Deterministic nonzero identifier for an outlined semantic code unit.
uint64_t stableCodeUnitID(::mlir::StringRef key);

/// Canonical source-authored identity for a semantic coverage entity. This
/// excludes importer node numbers and generated symbol leaves so unrelated IR
/// insertion cannot perturb coverage identities.
std::string functionalSemanticIdentity(::mlir::Operation *operation);

/// Stable nonzero v1 identity of a covergroup type.
uint64_t stableFunctionalTypeID(semantic::SVCovergroupTypeOp covergroup);

/// Whether overriding a captured reference mutates design/static storage
/// rather than activation-local automatic storage.
bool isStaticallyAllocatedOverrideTarget(::mlir::Value value);

/// Materialize deferred automatic covergroup clocking samplers at the design
/// anchor. Per-function lowering records plans but never mutates sibling
/// symbols, keeping the nested pass safe under MLIR's parallel pass manager.
::mlir::LogicalResult materializeCovergroupClockingSamplers(
    sim::SimDesignOp design, const class UnitLoweringInputs &loweringInputs);

/// Whether a packed semantic type is signed.
bool isSignedSemanticType(::mlir::Type type);

/// Whether an expression is signed.
bool isSignedExpression(::mlir::Operation *expression);

/// Whether a conversion extends the sign of its operand. An assignment or a
/// cast does if the operand is signed (IEEE 1800-2023 11.8.3), and an operand
/// of an expression only if the type propagated to it is signed too (11.8.2).
bool extendsSign(::mlir::Operation *conversion);

/// Whether an expression is an array whose singular elements are signed.
bool hasSignedElements(::mlir::Operation *expression);

/// Whether a type is an array whose singular elements are signed.
bool hasSignedElements(::mlir::Type type);

/// Packed width and four-state domain of a source semantic type.  These
/// queries are non-diagnostic so speculative lowering can decline a construct
/// without poisoning an otherwise supported fallback path.
std::optional<uint64_t> getSemanticPackedWidth(::mlir::Type type);
bool isFourStateSemanticType(::mlir::Type type);

/// Fixed SystemVerilog bitstream width of a semantic type.
///
/// Unlike the packed-width query used for SSA normalization, this includes
/// fixed unpacked arrays and aggregates, as required by `$bits`. Dynamic
/// bitstreams have no type-only width and return std::nullopt.
std::optional<uint64_t> getSemanticBitstreamWidth(::mlir::Type type);

/// Whether `op` is a fixed-size `$bits` call or a constant-folded array query
/// system function whose result depends only on the operand's elaborated type
/// without evaluating its operand (IEEE 1800-2023 20.6.2, 20.7).
bool isConstantSizeQueryCall(::mlir::Operation *op);

/// One source-level dimension of an elaborated SystemVerilog type.
///
/// Dimensions are ordered outermost first, matching the one-based dimension
/// index accepted by the array query system functions. Fixed dimensions retain
/// their declared direction and endpoints. The remaining kinds require an
/// object value (or an open-array descriptor) to answer range queries.
enum class SemanticDimensionKind : uint8_t {
  Fixed,
  String,
  DynamicArray,
  Queue,
  AssociativeArray,
  OpenArray,
};

struct SemanticDimension {
  SemanticDimensionKind kind = SemanticDimensionKind::Fixed;
  bool unpacked = false;
  int64_t left = 0;
  int64_t right = 0;
  ::mlir::Type indexType;

  bool isFixed() const { return kind == SemanticDimensionKind::Fixed; }
};

/// Source-level dimensions of a semantic type, ordered outermost first.
///
/// This is a shape query only: it never evaluates an object. Dynamic container
/// dimensions are represented explicitly so callers cannot accidentally fold
/// a value-dependent query as if it were a fixed range.
::mlir::SmallVector<SemanticDimension> getSemanticDimensions(::mlir::Type type);

/// Dimensions of `type`, the operand of the array query `call`. The frontend
/// adds those of packed typedefs, which the type itself no longer shows.
::mlir::FailureOr<::mlir::SmallVector<SemanticDimension>>
getArrayQueryDimensions(semantic::SVCallExpressionOp call, ::mlir::Type type);

/// Value of the array query function `name` for a fixed dimension.
std::optional<::llvm::APInt>
evaluateFixedArrayQuery(::llvm::StringRef name,
                        const SemanticDimension &dimension);

struct SemanticSelectionLayout {
  int64_t left;
  int64_t right;
  unsigned elementWidth;
};

/// Declared coordinates and logical element width of a fixed integral select.
/// The rightmost declared element occupies the least-significant bits.
std::optional<SemanticSelectionLayout>
getSemanticSelectionLayout(::mlir::Type type);

/// A packed integral semantic type: an integral or logic element, possibly
/// within packed arrays.
bool isPackedIntegralSemanticType(::mlir::Type type);
/// A real or realtime semantic type.
bool isRealSemanticType(::mlir::Type type);

/// Normalized type of a semantic node's `semantic_type` attribute.
::mlir::FailureOr<::mlir::Type>
getNormalizedSemanticType(::mlir::Operation *op);
/// The same for a caller that goes on when the node has no value type. Fails
/// without an error for a node that denotes no value, such as a clocking block,
/// a nested streaming concatenation or `$`, and reports any other failure.
::mlir::FailureOr<::mlir::Type>
queryNormalizedSemanticType(::mlir::Operation *op);
::mlir::FailureOr<::mlir::Type> normalizeSemanticType(::mlir::Type type,
                                                      ::mlir::Location location,
                                                      ::mlir::Operation *scope);
/// Lossless source-semantic type inventory used only by VPI reflection.
::mlir::FailureOr<::talos::sim::VPITypeSemanticsAttr>
makeVPITypeSemantics(::mlir::Type type, ::mlir::Location location,
                     ::mlir::ArrayAttr typedefLayers = {},
                     ::mlir::Operation *semanticOwner = nullptr);

inline constexpr ::llvm::StringLiteral vpiTypedefLayersAttrName =
    "vpi_typedef_layers";
inline constexpr ::llvm::StringLiteral vpiSourceTypeIdentityAttrName =
    "vpi_source_type_identity";
::mlir::FailureOr<dpi::AggregateABIAttr>
makeDPIAggregateABI(::mlir::Type semanticType, ::mlir::Type normalizedType,
                    ::mlir::Location location, ::mlir::Builder &builder,
                    bool compactTransport = false);

/// Whether a timing condition is decided by its watched storage being nonzero.
/// A `wait` on such an expression can suspend on the storage directly; anything
/// else -- a handle, whose truth is being non-null, or a real, whose truth is a
/// floating-point comparison -- has to re-evaluate the condition instead.
bool storageDecidesTruth(::mlir::Operation *expression);

/// Stable flat executable symbol for a semantic class reference. Semantic
/// paths may be nested and coexist with the generated design between passes;
/// executable descriptors therefore use their own collision-free namespace.
::mlir::StringAttr
getSimulationClassSymbol(::mlir::SymbolRefAttr semanticClass);
::mlir::StringAttr
getSimulationCovergroupSymbol(::mlir::SymbolRefAttr semanticCovergroup);

/// Stable flat reflection symbol for one elaborated virtual-interface
/// specialization and optional modport view. Unlike the opaque executable
/// specialization key, this names an immutable SimVPITypespecDeclOp.
::mlir::StringAttr getSimulationVirtualInterfaceTypespecSymbol(
    ::mlir::SymbolRefAttr semanticInterface, ::mlir::StringAttr modport);

/// Classify a canonical source-semantic type for the initial DPI-C ABI.
/// Diagnostics are issued at `location` for unsupported categories.
::mlir::FailureOr<DPIABIKind> getDPIABIKind(::mlir::Type type,
                                            ::mlir::Location location);

/// Elaborated hierarchical path of a semantic symbol, or its plain name.
::mlir::StringRef getHierarchyName(::mlir::Operation *op);

/// The authored spelling of getHierarchyName(op), which user-visible output
/// prints. The frontend records it where private compiler path components
/// (ClassPath.h) make the two differ.
::mlir::StringRef getDisplayHierarchyName(::mlir::Operation *op);

/// The authored spelling of a system call's elaborated scope, which %m and
/// the other scope-naming system tasks print; null if the call has none.
::mlir::StringAttr getSystemScopeDisplayPath(semantic::SVCallExpressionOp op);

/// Declared name of a semantic symbol, for diagnostics and debug info.
::mlir::StringRef getDebugName(::mlir::Operation *op);

/// The calls that a randomize() call selects one of when it runs, each for one
/// class that the object, or an object it contains, may have. The hooks of the
/// one selected run (IEEE 1800-2023 18.6.2).
::llvm::SmallVector<semantic::SVCallExpressionOp>
getRandomizePlans(semantic::SVCallExpressionOp randomize);

/// Whether another randomize() call selects this one.
bool isRandomizeAlternative(semantic::SVCallExpressionOp call);

/// The path that selects `op` from the instance body around it, such as `x`,
/// `x[1]` or `g[0].x`. An element of an instance array has no name of its own,
/// and objects in different generate blocks may share one.
::mlir::StringRef getInstanceMemberPath(::mlir::Operation *op);

/// The interface instance that declares `op` itself or in one of its generate
/// blocks, so that a virtual interface can select it by getInstanceMemberPath,
/// or null.
semantic::SVInstanceBodySymbolOp getInterfaceMemberOwner(::mlir::Operation *op);

/// The same for a variable that a subroutine or a named block of the interface
/// declares, and null for one that the interface declares itself.
semantic::SVInstanceBodySymbolOp getInterfaceLocalOwner(::mlir::Operation *op);

/// The interface member, as getInstanceMemberPath spells it, that a call
/// through a virtual interface names.
::mlir::StringRef
getVirtualInterfaceCalleeMember(semantic::SVCallExpressionOp call);

/// Creates semantic operations with fresh node IDs.
class SemanticOpFactory {
public:
  explicit SemanticOpFactory(::mlir::ModuleOp module)
      : builder(module.getContext()) {
    module.walk([&](::mlir::Operation *operation) {
      if (auto node = operation->getAttrOfType<::mlir::IntegerAttr>("node_id"))
        nextNode = std::max(nextNode, node.getInt() + 1);
    });
  }

  ::mlir::Operation *
  create(::mlir::OpBuilder &at, ::mlir::Location location,
         ::llvm::StringRef name,
         ::llvm::ArrayRef<::mlir::NamedAttribute> attributes) {
    ::mlir::OperationState state(location, name);
    state.addAttributes(attributes);
    state.addAttribute("node_id", builder.getI64IntegerAttr(nextNode++));
    state.addRegion();
    ::mlir::Operation *operation = at.create(state);
    operation->getRegion(0).push_back(new ::mlir::Block);
    return operation;
  }

  /// Gives every node of a cloned semantic tree a fresh identity.
  void renumber(::mlir::Operation *root) {
    root->walk([&](::mlir::Operation *operation) {
      if (operation->hasAttr("node_id"))
        operation->setAttr("node_id", builder.getI64IntegerAttr(nextNode++));
    });
  }

  ::mlir::Builder builder;

private:
  int64_t nextNode = 0;
};

/// Value and unknown planes of a parsed SystemVerilog integer literal.
struct ParsedConstant {
  ::llvm::APInt value;
  ::llvm::APInt unknown;
};

/// Parse a SystemVerilog integer literal into `width` bits. Explicitly sized
/// literals are first truncated or padded to their declared size. Unsized
/// based literals first acquire their self-determined width (at least 32 bits).
/// The resulting literal is then resized to `width` according to its
/// signedness and the unsized-X/Z extension rule.
::mlir::FailureOr<ParsedConstant> parseSVInteger(::mlir::StringRef spelling,
                                                 unsigned width,
                                                 ::mlir::Location location);

/// Preserve unknowns and leave room for signed range arithmetic.
::mlir::FailureOr<std::optional<::llvm::APInt>>
parseConstantIndex(::mlir::Operation *index, ::llvm::StringRef spelling,
                   ::mlir::Location location);
std::optional<unsigned> arrayOrdinal(::mlir::Type type,
                                     const std::optional<::llvm::APInt> &index);
/// The value of an index that is a known constant.
std::optional<::llvm::APInt> getConstantIndex(::mlir::Operation *index);
using IndexEvaluator =
    ::llvm::function_ref<std::optional<::llvm::APInt>(::mlir::Operation *)>;
/// The first element that a select of `array` with constant bounds in range
/// names.
std::optional<unsigned>
getConstantElement(::mlir::Operation *op, sim::UnpackedArrayType array,
                   ::mlir::Type resultType,
                   IndexEvaluator evaluate = getConstantIndex);
/// The bound of a simple part-select that names its lowest bit.
::llvm::APInt getLowerBound(const ::llvm::APInt &first,
                            const ::llvm::APInt &second, bool descending);
/// The lowest bit of a packed select at `index`, which may be out of range
/// (IEEE 1800-2023 11.5.1).
::llvm::APInt getPackedSelectionLow(const ::llvm::APInt &index,
                                    ir::SVRangeSelectionKind kind,
                                    int64_t sourceRight, bool descending,
                                    unsigned elementWidth,
                                    unsigned resultWidth);
/// The simulation types of a member, element or range select.
struct SelectTypes {
  ::mlir::Type source, result;
};
std::optional<SelectTypes> getSelectTypes(::mlir::Operation *select);
/// The offset and width in storage bits of what a member, element or range
/// select with constant bounds in range names in the value that it selects
/// from: one step of a longest static prefix (IEEE 1800-2023 11.5.3).
/// `evaluate` tells which bounds have a known value. `toBits` is set if a
/// member converts X and Z to 0 when it is read.
std::optional<std::pair<uint64_t, uint64_t>>
getStaticSelectWindow(::mlir::Operation *op,
                      IndexEvaluator evaluate = getConstantIndex,
                      bool *toBits = nullptr);
/// Whether `expr` contains a constant select index whose call must run at run
/// time because its effects can be observed.
bool hasObservableIndexCall(::mlir::Operation *expr);
/// The single subscript or indexed part-select base, if any (11.5.1).
::mlir::Operation *getSelectIndex(::mlir::Operation *select);
/// Whether every index operand of `select` is constant (using the elaborated
/// constant for mandatory constant range bounds and indexed widths).
bool isFixedSelect(::mlir::Operation *select);
/// What a longest static prefix that starts with `select`, an element of a
/// queue, dynamic or associative array, names of a packed element: the lowest
/// bit in the upper half and the width in the lower half. Without a known part
/// it is `wholeContainerElement`. The search ends at the ancestor `end`.
inline constexpr uint64_t wholeContainerElement = UINT32_MAX;
uint64_t getContainerElementBits(::mlir::Operation *select,
                                 ::mlir::Operation *end);
/// Whether an expression, also a string, has the same value throughout the
/// simulation.
bool isConstantString(::mlir::Operation *expression);
/// For a caller that asks more than once and has looked up the types of `op`.
std::optional<std::pair<uint64_t, uint64_t>>
getStaticSelectWindow(::mlir::Operation *op, const SelectTypes &types,
                      IndexEvaluator evaluate, bool *toBits = nullptr);

/// What an implicit wait observes at a static prefix (9.2.2.2.1).
/// A two-state member of a four-state packed aggregate converts on read
/// (7.2.1, 7.3.1). Carry this through calls as a negative width in
/// callee_read_windows. Whole reads omit the attribute for that variable.
struct SensitivityRead {
  uint64_t offset, width;
  bool toBits = false;
  bool operator==(const SensitivityRead &other) const {
    return offset == other.offset && width == other.width &&
           toBits == other.toBits;
  }
  static SensitivityRead decode(int64_t offset, int64_t width) {
    return {static_cast<uint64_t>(offset),
            width < 0 ? 0 - static_cast<uint64_t>(width)
                      : static_cast<uint64_t>(width),
            width < 0};
  }
};
using SensitivityReads = ::llvm::SmallVector<SensitivityRead, 1>;
/// Whether the member, element or range select `select` names a part of the
/// value that it selects from. A member of a class object or an interface is
/// no part of the handle.
bool selectsPart(::mlir::Operation *select);
/// Bits [low, low + width) in operand, starting at resultLow in the
/// expression. Width zero retains an operand for evaluation alone (11.3.5).
struct BitPiece {
  enum class Kind {
    /// The operand holds these bits.
    Mapped,
    /// The index of a select has no value yet. For storage, the pieces
    /// describe the entire value that it selects from. Otherwise the select
    /// is an operand, and this kind means that it is the whole expression.
    Unresolved,
    /// The bits lie outside of the selected value (11.5.1). There is no
    /// operand.
    Missing,
  };
  ::mlir::Operation *operand;
  uint64_t low, width, resultLow;
  Kind kind = Kind::Mapped;
  /// A two-state member or element holds these bits, so that x and z become 0
  /// when they are read or written (7.2.1, 10.9). The operand has four states.
  bool toBits = false;
  /// Copies of the bits next to each other, from a replication (11.4.12.1).
  uint64_t count = 1;
};
/// The intersection of a select with an operand that starts at `base`.
/// A captured index can resolve to a pattern at run time. Its remaining
/// constant selects use the same offsets as a statically known pattern.
inline BitPiece selectBitsOf(mlir::Operation *operand, uint64_t base,
                             uint64_t size, uint64_t low, uint64_t width) {
  uint64_t first = std::max(low, base);
  uint64_t end = std::min(low + width, base + size);
  if (first >= end)
    return {operand, 0, 0, 0};
  return {operand, first - base, end - first, first - low};
}

/// Map a value or destination in source order. The pieces of a packed value
/// start with the most significant one. Without `storage`, a two-state member
/// of a variable is an operand of its own, because it converts the bits. With
/// it, every operand is an entire variable or net.
::llvm::SmallVector<BitPiece>
mapExpressionBits(::mlir::Operation *expression,
                  IndexEvaluator evaluate = getConstantIndex,
                  bool storage = false);
/// Whether `pieces` name operands below `expression` for all of its bits.
bool resolvesBits(::llvm::ArrayRef<BitPiece> pieces,
                  ::mlir::Operation *expression);
/// The concatenation, replication or pattern under a chain of selects.
::mlir::Operation *getSelectedAggregate(::mlir::Operation *expression);

/// The receiver of a built-in array method that changes it in place, or null
/// (IEEE 1800-2023 7.5.3, 7.9.2, 7.10.2, 7.12.2).
::mlir::Operation *getMutatedReceiver(::mlir::Operation *operation);
/// Whether a method that changes its receiver returns an element of it
/// (IEEE 1800-2023 7.10.2.4, 7.10.2.5).
bool returnsElement(semantic::SVCallExpressionOp method);

/// Freeze the elaborated value and normalized type of a constant symbol.
/// The symbol must carry semantic_type and constant_value attributes.
::mlir::FailureOr<sim::FrozenConstantAttr>
freezeSemanticConstant(::mlir::Operation *symbol);
/// Freezes an elaborated constant spelling of `source`, normalized to
/// `normalized`, into a typed simulation constant.
::mlir::FailureOr<sim::FrozenConstantAttr>
freezeConstantSpelling(::mlir::Type normalized, ::mlir::Type source,
                       ::llvm::StringRef spelling, ::mlir::Location location,
                       bool escapedStrings = false);

/// Whether a value of `type` holds bits or real numbers that have no X or Z
/// state. A packed value has one state domain, also one with 2-state members.
bool hasTwoStateBits(::mlir::Type type);
/// Whether the expression `node` selects a part of an untagged union with
/// 4-state members.
bool isFourStateUnionPart(::mlir::Operation *node);
/// Whether a value of `type` holds the X and Z state of every bit of the
/// storage it covers: it has no 2-state bits and no padding.
bool holdsEveryBitState(::mlir::Type type);
/// Whether a value of `type` holds a named event.
bool holdsEvent(::mlir::Type type);
/// Whether the declared defaults in fixed storage require fresh containers.
bool holdsContainerDefault(::mlir::Type type);
/// The default of a nonexistent entry has null events (Table 7-1).
::mlir::Value createMissingElement(::mlir::OpBuilder &builder,
                                   ::mlir::Location location,
                                   ::mlir::Type type);
/// The default initial value of a normalized type (IEEE 1800-2023 Table 6-7):
/// all-unknown or zero bits, null handles, and a new event for each event the
/// type holds.
::mlir::Value createDefaultValue(::mlir::OpBuilder &builder,
                                 ::mlir::Location location, ::mlir::Type type);
/// Whether a value of `type` names an object or may be null.
bool isHandleType(::mlir::Type type);
/// The literal `null` as a value of `type`, or a null value when `type` has
/// no null (IEEE 1800-2023 5.15, 6.17, 8.4).
::mlir::Value createNullValue(::mlir::OpBuilder &builder,
                              ::mlir::Location location, ::mlir::Type type);
/// Marks each operation that computes `value`, a createDefaultValue result,
/// as part of a prepared class property initializer.
void markPreparedInitializer(::mlir::Value value);

/// Materializes the storage reference, net or driver that an argument of type
/// `type` with the capture metadata `attrs` stands for: a whole descriptor, or
/// the member, element, or bits of one that a view names.
::mlir::FailureOr<::mlir::Value> bindSignalCapture(::mlir::OpBuilder &builder,
                                                   ::mlir::Location location,
                                                   ::mlir::Type type,
                                                   ::mlir::DictionaryAttr attrs,
                                                   ::mlir::Value context);

/// Argument metadata describing how an entry argument is bound.
::mlir::DictionaryAttr
captureMetadata(::mlir::OpBuilder &builder, sim::CaptureKind kind,
                std::optional<uint64_t> descriptorId = std::nullopt);

/// The bit-stream width of a fixed bit-stream type: a packed value's own
/// width, or, for a fixed unpacked array or structure, the sum of its
/// elements' widths as IEEE 1800-2017 11.4.14 concatenates them. Empty for
/// anything whose width the compiler cannot know.
::std::optional<uint64_t> fixedBitStreamWidth(::mlir::Type type);

bool isOutputCall(semantic::SVCallExpressionOp call);
semantic::SVStringLiteralOp getOutputLiteral(::mlir::Operation *child);

/// Bytes [begin, end) of a format specifier and its letter in lower case.
struct OutputSpecifier {
  size_t begin, end;
  char letter;
};

/// Appends the conversion letter, in lower case, of each format specifier in
/// `format` that takes an argument (IEEE 1800-2023 21.2.1.1). Returns false
/// where `format` has an invalid specifier, which ends the walk. Optionally
/// records every specifier, also %m and %l.
bool parseOutputConversions(
    llvm::StringRef format, llvm::SmallVectorImpl<char> &result,
    llvm::SmallVectorImpl<OutputSpecifier> *specifiers = nullptr);

/// Bytes [begin, end) of a format, from one %v to another or the same, that
/// take `count` operands from the one at `operand` on. No text in them depends
/// on when or where the format is printed.
struct StrengthField {
  size_t begin, end;
  size_t operand, count;
};
/// The longest such parts of `format` when `operands` arguments follow it.
llvm::SmallVector<StrengthField> getStrengthFields(llvm::StringRef format,
                                                   size_t operands);

/// Whether the expression only names an assignment target. Output
/// actuals are also syntactic arguments for @* (9.4.2.2).
bool onlyTarget(::mlir::Operation *op, bool includeActuals = false);

/// Does this path belong to an instance selected by the virtual call?
inline bool isInstancePath(::llvm::StringRef path, ::llvm::StringRef instance) {
  return !instance.empty() && path.consume_front(instance) &&
         path.starts_with(".");
}

/// A class handle used only to reach a property or invoke a method is
/// excluded from always_comb (9.2.2.2.1). A value argument is a separate read.
inline bool isClassReceiver(::mlir::Operation *op) {
  auto *parent = op->getParentOp();
  if (::mlir::isa_and_nonnull<semantic::SVConditionalExpressionOp>(parent)) {
    auto children = getChildren(parent);
    if (children.size() >= 2 &&
        (children.back() == op || children[children.size() - 2] == op))
      return isClassReceiver(parent);
  }
  if (::mlir::isa_and_nonnull<semantic::SVConversionExpressionOp>(parent))
    return isClassReceiver(parent);
  auto call = ::mlir::dyn_cast_or_null<semantic::SVCallExpressionOp>(parent);
  if (!::mlir::isa_and_nonnull<semantic::SVMemberAccessExpressionOp>(parent) &&
      !(call &&
        (call.getHasThisClass() || call.getCalleeName() == "randomize")))
    return false;
  auto type = op->getAttrOfType<::mlir::TypeAttr>("semantic_type");
  if (!type || !::mlir::isa<semantic::ClassHandleType, semantic::MailboxType,
                            semantic::SemaphoreType, semantic::ProcessType>(
                   type.getValue()))
    return false;
  auto children = getChildren(parent);
  if (auto receiver = sim::get<sim::metadata::RandomReceiverIndex>(parent))
    return receiver.getUInt() < children.size() &&
           children[receiver.getUInt()] == op;
  return (!call || call.getHasThisClass()) && children.front() == op;
}

/// Whether `op`, which can be null, selects a member, an element or a range.
inline bool isSelect(::mlir::Operation *op) {
  return ::mlir::isa_and_nonnull<semantic::SVMemberAccessExpressionOp,
                                 semantic::SVElementSelectExpressionOp,
                                 semantic::SVRangeSelectExpressionOp>(op);
}
/// Whether `op` is the object that the running method belongs to (8.11).
inline bool namesOwnObject(::mlir::Operation *op) {
  auto named = ::mlir::dyn_cast<semantic::SVNamedValueExpressionOp>(op);
  return named && (named.getReferencedPath().ends_with(".this") ||
                   named.getReferencedPath().ends_with("::this"));
}
/// Whether `op` is a virtual interface used only to reach a member.
inline bool isVirtualReceiver(::mlir::Operation *op) {
  auto type = op->getAttrOfType<::mlir::TypeAttr>("semantic_type");
  return type && ::mlir::isa<semantic::VirtualInterfaceType>(type.getValue()) &&
         ::mlir::isa_and_nonnull<semantic::SVMemberAccessExpressionOp>(
             op->getParentOp());
}

/// Scopes and variables that `$dumpvars` calls in the design can dump
/// (IEEE 1800-2023 21.7.1.2).
struct DumpVarsCoverage {
  bool allVariables = false;
  llvm::DenseSet<::mlir::Operation *> coveredScopes;
  llvm::DenseSet<::mlir::Operation *> coveredVariables;

  void addCall(
      semantic::SVCallExpressionOp call, semantic::SVRootSymbolOp semanticRoot,
      llvm::function_ref<::mlir::Operation *(::mlir::SymbolRefAttr)>
          lookupSymbol);

  bool covers(::mlir::Operation *symbol) const;

private:
  llvm::DenseMap<::mlir::Operation *, int64_t> scopeRemainingDepth;
  void addScope(::mlir::Operation *scope, int64_t maxDepth);
};

} // namespace talos::simlowering

#endif // TALOS_LIB_CONVERSION_TALOSTOSIMULATION_DETAIL_H
