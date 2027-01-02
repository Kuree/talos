//===- SimulationOps.h - Executable simulation operations -------*- C++ -*-===//

#ifndef TALOS_DIALECT_SIMULATION_SIMULATIONOPS_H
#define TALOS_DIALECT_SIMULATION_SIMULATIONOPS_H

#include "talos/Dialect/Coverage/CoverageDialect.h"
#include "talos/Dialect/DPI/DPIAttrs.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Runtime/RuntimeTypes.h"
#include "talos/Dialect/Schedule/ScheduleEnums.h"
#include "talos/Dialect/Schedule/ScheduleFieldEnums.h"
#include "talos/Dialect/Simulation/SimulationAttrs.h"
#include "talos/Dialect/Simulation/SimulationDialect.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Dialect/Simulation/SimulationTypes.h"

#include "mlir/Bytecode/BytecodeOpInterface.h"
#include "mlir/IR/BuiltinTypes.h"
#include "mlir/Interfaces/CallInterfaces.h"
#include "mlir/Interfaces/CastInterfaces.h"
#include "mlir/Interfaces/ControlFlowInterfaces.h"
#include "mlir/Interfaces/FunctionInterfaces.h"
#include "mlir/Interfaces/InferIntRangeInterface.h"
#include "mlir/Interfaces/InferTypeOpInterface.h"
#include "mlir/Interfaces/MemorySlotInterfaces.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"

#include "mlir/Interfaces/ViewLikeInterface.h"
#include <string>

#include "talos/Dialect/Simulation/SimulationResources.h"
#include "talos/Dialect/Simulation/SimulationTraits.h"
#include "talos/Interfaces/LogicTransferInterface.h"
#include "talos/Interfaces/ScheduleAttrInterfaces.h"
#include "talos/Interfaces/SuspensionInterfaces.h"

namespace mlir {
class DominanceInfo;
} // namespace mlir

#define GET_OP_CLASSES
#include "talos/Dialect/Simulation/SimulationOps.h.inc"

namespace talos::sim {

/// Canonical name exposed by svGetNameFromScope for a physical scope.
std::string getDPIScopeName(SimScopeDeclOp scope);

/// Consumers need the complete sequence of committed values, including
/// multiple changes within a single scheduler time slot.
inline bool hasTransitionObservers(::mlir::Operation *operation) {
  return has<metadata::TransitionObservable>(operation) ||
         cov::has<cov::ToggleObservable>(operation);
}

/// Return the element type of a dynamic array, queue, or associative array.
/// Returns a null type for every other input.
::mlir::Type getContainerElement(::mlir::Type type);

/// Whether both types are dynamic arrays or queues with the same packed element
/// type, directly or in as many nested dynamic arrays or queues.
bool isPackedContainerPair(::mlir::Type left, ::mlir::Type right);

/// Unconditional semantic legality for inlining a simulation call.  These
/// rules are shared by every MLIR inlining client; profitability and growth
/// policy remain properties of the Talos-owned pass.
enum class InlineLegality {
  Legal,
  NotDefinedFunction,
  LateMetadata,
  Recursive,
  UnknownMetadata,
  UnfrozenDisplayScope,
  UnknownBoundaryMetadata,
  VPIFrameActivation,
  ObserverProcessControl,
};

bool hasLateInlineMetadata(SimDesignOp design);
InlineLegality getInlineCalleeLegality(SimFuncOp callee, bool calleeIsRecursive,
                                       bool designHasLateMetadata);
InlineLegality getInlineLegality(SimCallOp call, SimFuncOp callee);
/// Variant for clients that already computed call-graph SCC membership.
InlineLegality getInlineLegality(SimCallOp call, SimFuncOp callee,
                                 bool calleeIsRecursive);
/// Variant for clients that already cached callee-invariant legality.
InlineLegality getInlineLegality(SimCallOp call, SimFuncOp callee,
                                 InlineLegality calleeLegality);
::llvm::StringRef getInlineLegalityReason(InlineLegality legality);

/// Normalize direct instance-method calls to the ordinary zero-time call ABI.
/// This exposes their call edges to MLIR's call graph and inliner while class
/// receiver dispatch is still explicit in the IR.
::mlir::LogicalResult normalizeClassDirectCall(SimClassDirectCallOp call);
::mlir::LogicalResult normalizeClassDirectCalls(::mlir::Operation *root,
                                                uint64_t *count = nullptr);

/// Replace each select of a managed handle in `root` by a conditional branch to
/// the rest of its block. The arithmetic dialect does not lower a select of
/// these types. Returns whether it replaced one.
bool expandManagedSelects(::mlir::Operation *root);

/// Validate the transient source-name bindings frozen onto a prepared
/// simulation function. This is shared by the operation verifier and passes
/// that must remain defensive when verification between passes is disabled.
::mlir::LogicalResult verifyUnitBindings(SimFuncOp function);
/// As above, resolving VPI local declarations through `symbols`. A pass that
/// verifies many functions of one design shares one collection instead of
/// rebuilding the design's symbol table for each function.
::mlir::LogicalResult verifyUnitBindings(SimFuncOp function,
                                         ::mlir::SymbolTableCollection &symbols);

/// Return the source path carried by any supported unit-binding attribute.
/// Returns an empty string for an unrelated attribute.
::llvm::StringRef getUnitBindingPath(::mlir::Attribute binding);

/// Materialize one verified elaborated constant as normalized simulation SSA.
/// Packed aggregate shape is restored after creating its scalar value planes.
::mlir::FailureOr<::mlir::Value>
materializeFrozenConstant(::mlir::OpBuilder &builder, ::mlir::Location location,
                          FrozenConstantAttr constant);

/// Whether materializeKnownZero supports `type`: packed scalars and fixed
/// unpacked arrays and structs of them, but not other state such as strings,
/// handles and unpacked unions.
bool hasKnownZero(::mlir::Type type);

/// Materialize a value of `type` whose every bit is a known zero. Fails
/// unless hasKnownZero(type).
::mlir::FailureOr<::mlir::Value>
materializeKnownZero(::mlir::OpBuilder &builder, ::mlir::Location location,
                     ::mlir::Type type);

/// Whether an operation transfers execution to a scheduler continuation.
bool isSuspensionOp(::mlir::Operation *operation);
/// Whether an operation is a simulation-level suspending terminator that ends
/// a compute-graph fragment and resumes a continuation.
bool isSuspensionTerminator(::mlir::Operation *operation);
/// Whether an operation is a `simulation.suspend.*` wait: a suspension other
/// than a task call, process control or a control boundary.
bool isTypedSuspensionOp(::mlir::Operation *operation);

/// Whether a suspension always ends the activation and returns control to the
/// scheduler before the process resumes. Task calls, joins, and blocking
/// mailbox or semaphore operations may continue without a scheduler pass.
bool returnsToScheduler(::mlir::Operation *operation);

/// Whether a spawn starts the evaluator of a pending deferred assertion
/// report: it carries the ticket of a deferred enqueue (IEEE 1800
/// 16.4.1).
bool isDeferredReportSpawn(SimSpawnOp spawn);

/// Whether a spawn starts a $strobe or $fstrobe display, which runs once in
/// the Postponed region and samples its arguments there (IEEE 1800-2023
/// 21.2.2). Nothing waits for it.
bool isPostponedDisplaySpawn(SimSpawnOp spawn);

/// Whether a spawn starts a $monitor or $fmonitor process, which the same block
/// registers (IEEE 1800-2023 21.2.3, 21.3.2). Nothing waits for it.
bool isMonitorSpawn(SimSpawnOp spawn);

/// Whether an operation is a cold exit to the runtime from generated
/// combinational evaluation: a status, termination, or output effect, a read
/// of runtime-owned sampled history, a pending deferred assertion report, a
/// $strobe display, or the start of a $monitor.
/// A generated eval closure takes a checkpoint before its block instead of
/// calling the runtime.
bool isColdRuntimeCheckpoint(::mlir::Operation *operation);

/// Whether a string operator (IEEE 1800-2023 6.16) runs inline in a generated
/// eval activation: the pure ones read their operands' words, the allocating
/// ones use the activation's lazily entered GC lane. Formatting ($sformatf)
/// and scanning keep their runtime service.
bool isInlineStringOperation(::mlir::Operation *operation);

/// Whether a process is startup infrastructure that must reach its first
/// suspension or termination before ordinary initial actors begin.
bool isStartupEntryKind(EntryKind kind);

/// Whether a spawned actor of this kind and home runs ahead of the other queued
/// actors at startup.
bool isUrgentStartupActor(EntryKind kind, EventRegion homeRegion);

/// The descriptor of the variable that an argument of `function` captures.
std::optional<uint64_t> getCapturedDescriptor(SimFuncOp function,
                                              unsigned index);

/// The descriptor of the variable that `reference` names whole or in part, or
/// none if this is not known.
std::optional<uint64_t> getNamedDescriptor(::mlir::Value reference);

/// Whether the function argument `reference` names a part of an untagged union
/// with 4-state members, as a modport port can (IEEE 1800-2023 7.3, 25.5.4).
/// The storage of its 2-state bits can hold X and Z bits.
bool namesFourStateUnionPart(::mlir::BlockArgument reference);

/// Whether every incoming reference is a local allocation.
bool isLocalAllocation(::mlir::Value reference);

/// Whether `operation` is a store with `makes_referenced_element` that has one
/// of the two shapes which the lowering of a reference to an element makes:
/// a store through the path to an entry of an associative array, or a store of
/// a new array where the variable held a null one. No other store is one that
/// changes no value (IEEE 1800-2023 7.8.7).
bool makesReferencedElement(::mlir::Operation *operation);

/// Reserved priority wakeups: detached internal assertion or power observers.
bool isPrioritySignalResumeActor(SimFuncOp function);

/// Whether a source-visible code unit has a corresponding VPI object. Other
/// entry kinds are compiler/runtime infrastructure and are intrinsically
/// internal even when they do not carry the optional `internal` marker.
bool isVPIVisibleEntryKind(EntryKind kind);

/// An always procedure that runs before it waits starts among the initial
/// procedures (9.2.2.1). A mixed kernel with a connection's entry kind
/// starts after them so its always_comb or always_latch body runs at the
/// right time (9.2.2.2, 9.2.2.3).
inline constexpr auto startupWithoutSuspensionAttrName =
    ::talos::schedule::Field::StartsWithoutWaiting;

/// Marks a settling process whose root spawn belongs to a feature-local
/// computed-event startup chain and must retain that frozen position.
inline constexpr auto computedEventStartupAttrName =
    ::talos::schedule::Field::ComputedEventStartup;

/// Create the reference a planned view names inside `reference`.
::mlir::Value createStorageView(::mlir::OpBuilder &builder,
                                ::mlir::Location location,
                                ::mlir::Value reference,
                                const StorageView &view);

/// Whether two packed values or strings differ, X and Z included. For any other
/// type the answer is always yes.
::mlir::Value createValuesDiffer(::mlir::OpBuilder &builder,
                                 ::mlir::Location location, ::mlir::Value lhs,
                                 ::mlir::Value rhs);

/// Number of ordinary wait entries required by a suspension operation.
/// Computed-observer waits use their own variable-sized record.
uint32_t getWaitEntryCount(::mlir::Operation *operation);

/// Whether a value of `type` is or has a queue, dynamic array or associative
/// array.
bool containsSequentialContainer(::mlir::Type type);

/// A copy of `value` that shares no such container with it.
::mlir::Value cloneSequentialValue(::mlir::OpBuilder &builder,
                                   ::mlir::Location location,
                                   ::mlir::Value value);

/// Materializes the default value of \p type at \p location, or returns a
/// null value for a type without one.
::mlir::Value materializeDefaultValue(::mlir::OpBuilder &builder,
                                      ::mlir::Location location,
                                      ::mlir::Type type);

/// Whether `allocation` can be promoted into SSA values without violating
/// cyclic reentry initialization or control-boundary resume semantics
/// (IEEE 1800-2023 6.21, 9.6.2). Pass a precomputed `dominance` when checking
/// multiple allocations in the same function.
bool isPromotableLocalSlot(SimRefAllocOp allocation,
                           ::mlir::DominanceInfo *dominance = nullptr);

} // namespace talos::sim

#endif // TALOS_DIALECT_SIMULATION_SIMULATIONOPS_H
