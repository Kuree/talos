//===- LowerUnit.h - Frozen semantic unit lowering internals ----*- C++ -*-===//
//
// Shared implementation state for the semantic groups that lower one frozen
// `simulation.func`. This is private to the Talos-to-simulation conversion.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_LIB_CONVERSION_TALOSTOSIMULATION_LOWERUNIT_H
#define TALOS_LIB_CONVERSION_TALOSTOSIMULATION_LOWERUNIT_H

#include "ContainerElementDescriptor.h"
#include "Detail.h"
#include "PrepareRandomFunctions.h"
#include "UnitLoweringInputs.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/IR/IRMapping.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/ScopeExit.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/Support/SaveAndRestore.h"

#include <array>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace talos::simlowering {

/// The region where a wait of `function` that ends in the Observed region
/// resumes: Active for a module process, Reactive for a program process.
sim::EventRegionAttr getPostObservedResume(sim::SimFuncOp function);

uint64_t getStableTypeID(::mlir::Type type, uint32_t descriptorFlags = 0);

::mlir::FailureOr<::mlir::Value>
lowerStringLiteralValue(::mlir::OpBuilder &builder,
                        ::mlir::Operation *operation, ::mlir::Type type,
                        ::mlir::Location location);

/// A node of an outlined body can use storage directly, through a call or
/// through an observer. In particular, the body itself evaluates the indices
/// of a clocking input when it arms an event (IEEE 1800-2023 14.15).
struct OutlineBindings {
  ::llvm::StringSet<> paths;
  ::llvm::StringSet<> thisPaths;
  bool usesThis = false;

  OutlineBindings() = default;
  OutlineBindings(sim::SimFuncOp parent, ::mlir::Value receiver);
  void collect(::mlir::Operation *node);
};

/// Names the `file.epoch` at which an $fstrobe or $fmonitor was called in the
/// process that displays for it.
inline constexpr ::llvm::StringLiteral fileEpochPath = "$file.epoch";

class UnitLowering {
public:
  UnitLowering(sim::SimFuncOp function,
               const UnitLoweringInputs &loweringInputs);

  ::mlir::LogicalResult lower(::mlir::ArrayRef<::mlir::Operation *> roots);

  /// The variable a reference is a view of, and the bits of it the reference
  /// names: all of them when an index is dynamic.
  struct ReferenceWindow {
    ::mlir::Value root;
    uint64_t offset;
    uint64_t width;
  };
  static ReferenceWindow getReferenceWindow(::mlir::Value reference);

  UnitOutlines outlines;
  /// Where the innermost statement that failed stands, if any did.
  std::optional<::mlir::Location> failedStatement;

  friend class ConcurrentAssertionLowering;
  friend class RandomizeLowering;
  friend ::mlir::LogicalResult materializeCovergroupClockingSamplers(
      sim::SimDesignOp design, const UnitLoweringInputs &loweringInputs);

private:
  UnitLowering(sim::SimFuncOp function,
               const UnitLoweringInputs &loweringInputs,
               sim::SimDesignOp design, sim::SimCodeUnitDeclOp declaration);

  void inheritProceduralRegion(sim::SimFuncOp child);
  UnitLoweringInputs::CodeUnit getCodeUnit();
  ::mlir::OpBuilder getOutlineBuilder(bool after = false) {
    return outlines.builder(function.getContext(), after);
  }

  ::mlir::LogicalResult lowerRoots(::mlir::ArrayRef<::mlir::Operation *> roots);
  ::mlir::LogicalResult materializeProceduralAssertionFlushPoints();

  template <typename T>
  T lookupNearestSymbolFrom(::mlir::Operation *from,
                            ::mlir::SymbolRefAttr symbol) {
    // Source scopes and outlined clones inside this function are owned by this
    // worker. Keep their tables private so erasing those scopes cannot leave
    // stale operation pointers in the shared parent analysis.
    auto *scope = ::mlir::SymbolTable::getNearestSymbolTable(from);
    if (scope && function->isAncestor(scope))
      return localSymbols.lookupNearestSymbolFrom<T>(from, symbol);
    // A detached outline has no enclosing symbol table. Its design and
    // module are the ones captured by the outer worker.
    if (!scope || scope == designOp)
      return ::mlir::dyn_cast_or_null<T>(
          snapshot.symbols.lookup(symbol.getRootReference()));
    return loweringInputs.lookupNearestSymbolFrom<T>(from, symbol);
  }

  struct LoweredOutputList {
    ::mlir::SmallVector<::mlir::Value> items;
    ::mlir::SmallVector<int32_t> flags;
  };

  /// What the process of a monitor waits on.
  struct MonitorWait {
    ::mlir::SmallVector<::mlir::Value, 2> observers;
    /// The last of its variables with the values in the last line.
    ::mlir::Operation *lastVariable = nullptr;
  };

  struct CapturedLValue {
    enum class Kind {
      Reference,
      Missing,
      CovergroupOption,
      PackedDynamicSlice,
      PackedValueSlice,
      ContainerElement,
      ContainerSlice,
      AssociativeElement,
      AggregateElement,
      AggregateDynamicElement,
      AggregateSlice,
      StringCharacter,
      StringValueCharacter,
      Concatenation,
    };

    Kind kind = Kind::Reference;
    ::mlir::Operation *semanticNode = nullptr;
    ::mlir::Type type;
    ::mlir::Value reference;
    ::mlir::Value container;
    ::mlir::Value index;
    ::mlir::Value limit;
    /// A wildcard associative array element's key as written, before it was
    /// boxed into `index`: a write through a key with x or z bits is ignored.
    ::mlir::Value wildcardKey;
    /// Coverage members have logical storage in the runtime. Static members
    /// additionally retain their ordinary design reference for field reads.
    semantic::SVCovergroupTypeOp coverageGroup;
    ::mlir::Operation *coverageItem = nullptr;
    uint64_t coverageItemID = 0;
    sim::CovergroupInstanceOptionKind coverageOption =
        sim::CovergroupInstanceOptionKind::Weight;
    /// Dynamic source indices of an unpacked aggregate slice. They are
    /// captured once with the rest of the lvalue address and replayed in
    /// left-to-right result order.
    ::mlir::SmallVector<::mlir::Value> indices;
    uint64_t lowBit = 0;
    /// First bit in the enclosing packed value.
    uint64_t resultLow = 0;
    /// Offset of the in-bounds bits in a delayed packed assignment.
    unsigned sourceLow = 0;
    /// Out-of-range bits added on either side of a packed slice's base so that
    /// a select wider than the base still names one contiguous window.
    uint64_t padding = 0;
    unsigned ordinal = 0;
    std::vector<CapturedLValue> children;
  };

  struct PackedSelectionAddress {
    ::mlir::Type scalarResultType;
    // A constant write may have only a partial view of the requested bits.
    unsigned sourceLow = 0, selectedWidth = 0;
    bool constant = false;
    uint64_t lowBit = 0;
    ::mlir::Value dynamicLow;
    /// See CapturedLValue::padding. `dynamicLow` already counts it.
    uint64_t padding = 0;
  };

  struct QueueSliceAddress {
    ::mlir::Value start;
    ::mlir::Value count;
    ::mlir::Value valid;
  };

  ::mlir::FailureOr<::mlir::Value> lowerExpression(::mlir::Operation *op,
                                                   bool lvalue = false);
  struct StaticReadWindow {
    ::mlir::Value reference;
    uint64_t offset;
    uint64_t width;
    /// A member access through a virtual interface handle, when the window
    /// is within that member of each instance the handle can select; then
    /// `reference` is null.
    ::mlir::Operation *virtualMember = nullptr;
    bool toBits = false;
  };
  /// `nets` also gives the window of a net that is read by its simple name.
  std::optional<StaticReadWindow> getStaticReadWindow(::mlir::Operation *op,
                                                      bool nets = false);
  std::optional<StaticReadWindow>
  convertedChange(semantic::SVSignalEventControlOp event);
  /// Adds `window` to implicit sensitivity.
  bool recordReadWindow(const StaticReadWindow &window);
  bool recordStaticReadWindow(::mlir::Operation *op);
  ::mlir::FailureOr<::mlir::Value> readBitPieces(::mlir::Operation *op);
  /// Notes the elements of an unpacked assignment pattern that the constant
  /// `select` of it leaves out. They are evaluated, but nothing waits for them.
  void leaveOutElements(::mlir::Operation *select);
  ::llvm::SmallPtrSet<::mlir::Operation *, 4> leftOutElements;
  ::mlir::FailureOr<::mlir::Value>
  readOperand(::mlir::Operation *op, ::llvm::ArrayRef<SensitivityRead> reads);
  /// Evaluates a constant select index whose call can be observed in place and
  /// discards its value while keeping its side effects and sensitivity.
  ::mlir::LogicalResult evaluateObservableIndex(::mlir::Operation *index);
  bool recordOperandWindow(::mlir::Operation *op,
                           const StaticReadWindow &window, bool &netViews);
  ::mlir::FailureOr<::mlir::Value> joinBits(::mlir::ValueRange inputs,
                                            ::mlir::Type resultType,
                                            ::mlir::Location location);
  /// The handle and the addresses of the items of one port expression.
  struct ModportAccess {
    ::mlir::Value handle;
    ::llvm::SmallDenseMap<::mlir::Operation *, ::mlir::Value, 4> items;
  };
  ::mlir::LogicalResult bindModport(::mlir::Operation *access,
                                    ModportAccess &binding);
  /// Makes the value that instance `index` passes to the common block, from the
  /// i1 value that says that the handle names this instance.
  using InstanceProjection = ::llvm::function_ref<::mlir::FailureOr<
      ::mlir::Value>(unsigned index, ::mlir::Value equal)>;
  ::mlir::LogicalResult dispatchInterface(
      ::mlir::Value handle, ::mlir::Block *valid,
      ::llvm::ArrayRef<std::pair<uint64_t, uint64_t>> targets,
      ::llvm::function_ref<::mlir::ValueRange(unsigned)> arguments,
      ::mlir::Location location, bool clocked = false,
      InstanceProjection project = {});
  /// Evaluates or reuses the virtual-interface receiver expression of `op`.
  ::mlir::FailureOr<::mlir::Value>
  lowerVirtualInterfaceBase(semantic::SVMemberAccessExpressionOp op,
                            bool resetReadWindow = false);
  /// Reads the part of a built-in net that a chain of constant member and
  /// element selects names through one view for each select, and watches only
  /// that part. Null when `op` is not such a chain.
  ::mlir::FailureOr<::mlir::Value> lowerStaticNetRead(::mlir::Operation *op);
  /// The part of `net` that `selects`, constant member and element selects from
  /// the outermost value inwards, name through one view for each. Null when
  /// one of them has no view of its own, or selects a member of a tagged union
  /// without `taggedMembers`, whose read has to check the tag.
  ::mlir::FailureOr<::mlir::Value>
  lowerNetView(::mlir::Value net, ::mlir::ArrayRef<::mlir::Operation *> selects,
               ::mlir::Location location, bool taggedMembers = false);
  /// The element of `net` that `op` selects with a variable index. `valid`,
  /// null at first, becomes whether this and the selects before name an
  /// element.
  ::mlir::FailureOr<::mlir::Value>
  lowerVariableNetView(::mlir::Value net, ::mlir::Operation *op,
                       ::mlir::Value &valid, ::mlir::Location location);
  /// The scalar net that `op` selects, for $countdrivers, or for %v if `value`
  /// is the value of `op` (IEEE 1800-2023 21.2.1.4, D.2). A null handle where
  /// the select names no element. Null when `op` selects no net.
  ::mlir::FailureOr<::mlir::Value> lowerScalarNet(::mlir::Operation *op,
                                                  ::mlir::Value value = {});
  /// Evaluates the operands of the selects of `op` that have side effects, so
  /// that `op` can be lowered twice. The caller drops the `captured` ones from
  /// expressionCaptures.
  ::mlir::LogicalResult
  captureSelectOperands(::mlir::Operation *op,
                        ::llvm::SmallVectorImpl<::mlir::Operation *> &captured);
  /// Addresses the bits that `op` selects. `index`, if given, takes the place
  /// of the first index of `op`.
  ::mlir::FailureOr<PackedSelectionAddress> lowerPackedSelectionAddress(
      ::mlir::Operation *op, ::mlir::Type sourceValueType,
      ::mlir::Type resultType, bool constantOnly = false,
      bool clipWrite = false, bool pad = true,
      ::mlir::Operation *index = nullptr);
  /// Surround `scalar` with `padding` out-of-range bits on either side. Reads
  /// of the padding see x, matching what IEEE 1800-2023 11.5.1 requires of a
  /// select position outside the value.
  ::mlir::FailureOr<::mlir::Value>
  padSelectionWindow(::mlir::Value scalar, uint64_t padding,
                     ::mlir::Location location);
  /// Recover the original value from a window produced by padSelectionWindow,
  /// dropping whatever a write placed in the padding.
  ::mlir::FailureOr<::mlir::Value>
  unpadSelectionWindow(::mlir::Value padded, uint64_t padding,
                       ::mlir::Type scalarType, ::mlir::Location location);
  /// Emit the source index of every element an unpacked-array range selection
  /// of `source` produces, in result order. `bounds` are the selection's two
  /// index expressions and `count` the number of elements selected.
  ::mlir::FailureOr<::mlir::SmallVector<::mlir::Value>>
  unpackedSliceIndices(semantic::SVRangeSelectExpressionOp range,
                       ::mlir::ArrayRef<::mlir::Operation *> bounds,
                       sim::UnpackedArrayType source, unsigned count,
                       ::mlir::Location location);
  /// Resolve and clamp the two bounds of a queue slice. Unknown bounds and an
  /// empty or reversed interval produce a zero count, as required by IEEE
  /// 1800-2017 7.10.1.
  ::mlir::FailureOr<QueueSliceAddress>
  lowerQueueSliceAddress(semantic::SVRangeSelectExpressionOp range,
                         ::mlir::ArrayRef<::mlir::Operation *> bounds,
                         ::mlir::Value queue, ::mlir::Location location);
  ::mlir::FailureOr<::mlir::Value>
  lowerContextDeterminedExpression(::mlir::Operation *op);
  ::mlir::FailureOr<::mlir::Value> lowerNestedObjectValue(::mlir::Operation *op,
                                                          bool lvalue);
  ::mlir::FailureOr<::mlir::Value>
  lowerNamedValue(semantic::SVNamedValueExpressionOp op, bool lvalue);
  ::mlir::FailureOr<::mlir::Value>
  lowerStaticClockingVariable(::mlir::Operation *op, bool lvalue);
  ::mlir::FailureOr<::mlir::Value> lowerReferencedValue(::mlir::Operation *op,
                                                        ::mlir::StringRef path,
                                                        bool lvalue);
  ::mlir::FailureOr<::mlir::Value> lowerLiteral(::mlir::Operation *op);
  ::mlir::FailureOr<::mlir::Value> lowerConcatenation(::mlir::Operation *op);
  ::mlir::FailureOr<::mlir::Value> lowerReplication(::mlir::Operation *op);
  ::mlir::FailureOr<::mlir::Value>
  lowerStreaming(semantic::SVStreamingConcatenationExpressionOp op,
                 ::mlir::Type assignmentType = {});
  bool streamContainsFourState(::mlir::Type type) const;
  bool streamNodeContainsFourState(::mlir::Operation *node) const;
  ::mlir::FailureOr<::mlir::Value> createBitStream(bool fourState,
                                                   ::mlir::Location location);
  /// Appends the bit stream of `value` at `outputIndex` and returns the index
  /// after it. `allowHiddenRoot` exports a direct `this` class root with its
  /// local members.
  ::mlir::FailureOr<::mlir::Value>
  appendToBitStream(::mlir::Value value, ::mlir::Value stream,
                    ::mlir::Value outputIndex, bool fourState,
                    ::mlir::Location location, bool allowHiddenRoot = false);
  enum class StreamOperation { Pack, Unpack };
  ::mlir::FailureOr<::mlir::Value> reorderBitStream(::mlir::Value stream,
                                                    uint64_t slice,
                                                    StreamOperation operation,
                                                    ::mlir::Location location,
                                                    ::mlir::Value limit = {});
  ::mlir::FailureOr<::mlir::Value> materializeDynamicBitStreamTarget(
      ::mlir::Value stream, ::mlir::Value totalWidth, ::mlir::Type targetType,
      ::mlir::Location location, ::mlir::Value packedSource = {},
      ::mlir::Value sourceStart = {});
  ::mlir::FailureOr<::mlir::Value> materializeCompositeBitStreamTarget(
      ::mlir::Value stream, ::mlir::Value totalWidth, ::mlir::Type targetType,
      ::mlir::Location location, ::mlir::Value packedSource = {});
  ::mlir::FailureOr<::mlir::Value>
  sliceStreamingContainer(::mlir::Value container, ::mlir::Operation *withRange,
                          ::mlir::Location location);
  ::mlir::FailureOr<::mlir::Value>
  lowerMember(semantic::SVMemberAccessExpressionOp op, bool lvalue);
  using InterfaceProjection =
      ::llvm::function_ref<::mlir::FailureOr<::mlir::Value>(
          uint64_t, ::mlir::Value, ::mlir::Value)>;
  ::mlir::FailureOr<::mlir::Value>
  lowerVirtualInterfaceMember(semantic::SVMemberAccessExpressionOp op,
                              ::mlir::Value interface, ::mlir::Type elementType,
                              bool lvalue, ::mlir::Type projected = {},
                              InterfaceProjection project = {});
  // Only the selected instance can supply the concrete class type. Project
  // to a common value or reference before leaving its branch (25.9).
  struct InterfaceObject {
    semantic::SVMemberAccessExpressionOp base;
    ::mlir::SmallVector<::mlir::Operation *> steps;
  };
  std::optional<InterfaceObject>
  matchVirtualInterfaceObject(::mlir::Operation *op);
  ::mlir::FailureOr<::mlir::Value> projectInterfaceObject(
      const InterfaceObject &path, ::mlir::Type resultType, bool write,
      ::llvm::function_ref<::mlir::FailureOr<::mlir::Value>(::mlir::Value)>
          use);
  sim::SimClassFieldDeclOp
  resolveConcreteClassField(::mlir::FlatSymbolRefAttr concreteClass,
                            ::mlir::FlatSymbolRefAttr prototypeClass,
                            ::mlir::FlatSymbolRefAttr prototypeField);
  std::optional<uint64_t> resolveConcreteStaticClassStorage(
      uint64_t scopeID, ::mlir::FlatSymbolRefAttr concreteClass,
      ::mlir::FlatSymbolRefAttr prototypeClass, ::mlir::Operation *memberOp);
  ::mlir::FailureOr<::mlir::Value> lowerVirtualInterfaceInstanceMember(
      ::mlir::Value interface, sim::VirtualInterfaceType selectedInterface,
      ::mlir::StringAttr member, ::mlir::Location location);
  ::mlir::FailureOr<::mlir::Value>
  lowerVirtualInterfaceReceiverMembers(::mlir::Operation *expression,
                                       ::mlir::Value interface,
                                       ::mlir::Location location);
  /// The handle that the member access `op` selects from, after the interface
  /// instances nested in it that `op` names.
  ::mlir::FailureOr<::mlir::Value>
  lowerVirtualInterfaceReceiver(semantic::SVMemberAccessExpressionOp op);
  /// The cached storage, net or driver handle of one virtual-interface target
  /// descriptor, created at function entry so every use is dominated.
  ::mlir::Value getVirtualInterfaceHandle(uint64_t descriptorID,
                                          ::mlir::Type handleType,
                                          ::mlir::Location location);
  /// The descriptors that reading virtual-interface member `op` can select at
  /// run time, with their handle type. Null when `op` reads no such storage
  /// or net.
  ::mlir::FailureOr<std::pair<
      const ::mlir::SmallVector<std::pair<uint64_t, uint64_t>> *, ::mlir::Type>>
  lookupVirtualInterfaceReadTargets(semantic::SVMemberAccessExpressionOp op);
  /// The storage and net handles that reading virtual-interface member `op`
  /// can select at run time.
  ::mlir::FailureOr<::mlir::SmallVector<::mlir::Value>>
  getVirtualInterfaceReadTargets(semantic::SVMemberAccessExpressionOp op);
  /// Whether `expression` reads a virtual-interface member that can select
  /// more than one storage, so its target changes with the interface handle.
  bool selectsAmongVirtualInterfaceTargets(::mlir::Operation *expression);
  /// Whether some elaborated interface instance has the type of `handle`.
  bool hasVirtualInterfaceInstance(sim::VirtualInterfaceType handle);
  /// Reports the runtime null-handle error of an access through a virtual
  /// interface that cannot select any instance, then continues in an
  /// unreachable block with a placeholder of `type`, if any.
  ::mlir::FailureOr<::mlir::Value>
  emitNullVirtualInterfaceAccess(::mlir::Type type, ::mlir::Location location);
  ::mlir::FailureOr<::mlir::Value>
  lowerVirtualInterfaceClock(semantic::SVMemberAccessExpressionOp op,
                             ::mlir::Value interface);
  /// Stop with a run-time error unless the tagged union `input` holds member
  /// `ordinal`, or, when `denotesStorage` is given, it is false.
  ::mlir::LogicalResult
  guardTaggedUnionMember(::mlir::Value input, unsigned ordinal,
                         ::mlir::Location location,
                         ::mlir::Value denotesStorage = {});
  ::mlir::FailureOr<::mlir::Value>
  lowerTaggedUnion(semantic::SVTaggedUnionExpressionOp op);
  ::mlir::FailureOr<::mlir::Value>
  lowerAssignmentPattern(::mlir::Operation *op, bool lvalue);
  /// An element or default `node` of an assignment pattern, converted to
  /// `target`. The pattern does not convert a `default: null` setter, so
  /// `null` takes the target's type here.
  ::mlir::FailureOr<::mlir::Value> lowerPatternElement(::mlir::Operation *node,
                                                       ::mlir::Type target);
  ::mlir::FailureOr<::mlir::Value> lowerNewArray(::mlir::Operation *op);
  ::mlir::FailureOr<::mlir::Value>
  lowerSelection(::mlir::Operation *op, bool lvalue,
                 ::mlir::Value selectedBase = {});
  /// Lower one dynamic-array or queue index. Queue `$` expressions observe
  /// `container`'s current last index for reads and captured lvalues alike.
  ::mlir::FailureOr<::mlir::Value> lowerSequentialContainerIndex(
      ::mlir::Operation *index, ::mlir::Type containerType,
      ::mlir::Value container, ::mlir::Location location);
  ::mlir::FailureOr<::mlir::Value>
  lowerAssignment(semantic::SVAssignmentExpressionOp op);
  ::mlir::FailureOr<::mlir::Value> lowerStreamingAssignment(
      semantic::SVStreamingConcatenationExpressionOp destination,
      ::mlir::Value source, semantic::SVAssignmentExpressionOp assignment = {},
      ::mlir::Operation *control = nullptr, bool nonblocking = false);
  ::mlir::FailureOr<::llvm::SmallVector<::mlir::Value>>
  suspendAssignmentValues(::mlir::Operation *control, ::mlir::ValueRange values,
                          ::mlir::Location location);
  ::mlir::FailureOr<::mlir::Value>
  readBitStreamValue(::mlir::Value stream, ::mlir::Value start,
                     ::mlir::Type type, ::mlir::Location location);
  ::mlir::FailureOr<::mlir::Value>
  readBitStreamTarget(::mlir::Value stream, ::mlir::Value &cursor,
                      ::mlir::Type type, ::mlir::Location location);
  /// Lay the left-justified bit stream `packed` into a value of `type`, which
  /// may be a fixed unpacked aggregate. `highBit` is the position just above
  /// the next leaf's bits and drops as the stream is consumed.
  ::mlir::FailureOr<::mlir::Value>
  unflattenBitStreamValue(::mlir::Value packed, uint64_t &highBit,
                          ::mlir::Type type, ::mlir::Location location);
  std::optional<uint64_t> rawScanByteSize(::mlir::Type type, bool fourState);
  ::mlir::LogicalResult lowerClockingOutputAssignment(
      semantic::SVMemberAccessExpressionOp clockingVariable,
      ::mlir::Operation *destination, ::mlir::Value value,
      ::mlir::Location location,
      semantic::SVCycleDelayControlOp cycleDelay = {});
  /// The declaration of a clocking variable that is driven through an output
  /// expression rather than one signal, or null.
  semantic::SVClockVarSymbolOp
  getClockingOutputDeclaration(::mlir::Operation *clockingVariable);
  ::mlir::LogicalResult lowerStaticClockingOutputAssignment(
      ::mlir::Operation *clockingVariable, ::mlir::Operation *destination,
      ::mlir::Value value, ::mlir::Location location,
      semantic::SVCycleDelayControlOp cycleDelay = {});
  ::mlir::FailureOr<::mlir::Value>
  lowerClockingOutputTarget(::mlir::Operation *destination,
                            ::mlir::Operation *clockingVariable,
                            ::mlir::Value target);
  /// The bits [low, low + width) of a clocking output, which `reference`
  /// holds.
  struct ClockingPart {
    ::mlir::Value reference;
    ::mlir::Type type;
    uint64_t low;
    unsigned width;
  };
  /// Adds the signals that hold the bits of `target`, which starts at bit `low`
  /// of the clocking output. Bits outside of a signal have none (11.5.1).
  ::mlir::LogicalResult
  collectClockingOutputParts(const CapturedLValue &target, uint64_t low,
                             ::mlir::Location location,
                             ::llvm::SmallVectorImpl<ClockingPart> &parts);
  /// Drives `value` to `target`, or to the bits of it that `selection` names.
  ::mlir::LogicalResult driveClockingOutputParts(
      ::mlir::Operation *clockingVariable, const CapturedLValue &target,
      const std::optional<PackedSelectionAddress> &selection,
      ::mlir::Value clock, ::mlir::Value value, ::mlir::Location location,
      semantic::SVCycleDelayControlOp cycleDelay, ::mlir::Value edgeSkewClock);
  ::mlir::LogicalResult emitClockingOutputDrive(
      ::mlir::Operation *destination, ::mlir::Value target, ::mlir::Value clock,
      ::mlir::Value value, bool virtualInterface, ::mlir::Location location,
      ::mlir::Value virtualInterfaceHandle = {},
      ::mlir::Value edgeSkewClock = {},
      semantic::SVCycleDelayControlOp cycleDelay = {}, unsigned component = 0);
  /// Whether `captured` names bits outside of a net, so that its driver, if it
  /// has one, is narrower than its type and starts at bit `sourceLow` (11.5.1).
  bool isClippedDriver(const CapturedLValue &captured);
  ::mlir::FailureOr<CapturedLValue>
  captureLValue(::mlir::Operation *destination, ::mlir::Location location);
  /// Capture the target of a plain write, which writes it without reading it.
  ::mlir::FailureOr<CapturedLValue>
  captureWriteTarget(::mlir::Operation *destination, ::mlir::Location location);
  /// Captures the target of the compound assignment, increment or decrement
  /// `update` and reads its value into `oldValue`.
  ::mlir::FailureOr<CapturedLValue>
  captureUpdateTarget(::mlir::Operation *update,
                      ::mlir::Operation *destination, ::mlir::Value &oldValue,
                      ::mlir::Location location);
  /// Lower the reference a plain write stores through, such as an output
  /// actual or a system task destination: it is written without being read.
  ::mlir::FailureOr<::mlir::Value>
  lowerWriteTarget(::mlir::Operation *destination);
  /// Whether one reference can name `destination`. None can for a
  /// concatenation, bits of a property or of an element of a dynamic array, or
  /// a character of a string.
  bool hasReference(::mlir::Operation *destination);
  /// Reads whether a system call has stored into `copy`; null when it always
  /// has.
  ::mlir::Value emitWasStored(::mlir::Value copy);
  /// The index of a part-select of packed storage and where it lies.
  struct PartSelectBounds {
    /// The two-state value of the index.
    ::mlir::Value low;
    /// The whole selection lies inside of its base.
    ::mlir::Value inside;
    /// The highest index of a selection inside of the base.
    int64_t last = 0;
  };
  /// Continue only for a known index; an index with X or Z goes to `unknown`.
  PartSelectBounds testPartSelect(const CapturedLValue &selection,
                                  unsigned width, ::mlir::Block *unknown,
                                  ::mlir::Location location);
  ::mlir::Value createPartSelectIndex(const PartSelectBounds &bounds,
                                      int64_t index, ::mlir::Location location);
  /// For a selection that reaches over one end of its base: a reference to the
  /// first or last `width` bits there, and the index of the selection in them.
  std::pair<::mlir::Value, ::mlir::Value>
  selectBoundaryWindow(const CapturedLValue &selection,
                       const PartSelectBounds &bounds, unsigned width,
                       ::mlir::Location location);
  /// Read or write a dynamic part-select. Inside of its base this is an access
  /// to the selected bits alone. The size of the code does not depend on the
  /// width.
  ::llvm::FailureOr<::mlir::Value>
  loadPartSelect(const CapturedLValue &selection, ::mlir::Location location);
  /// The bits [low, low + width) of a packed scalar.
  ::mlir::Value extractScalarBits(::mlir::Value scalar, uint64_t low,
                                  unsigned width, ::mlir::Location location);
  ::llvm::LogicalResult storePartSelect(const CapturedLValue &selection,
                                        ::mlir::Value value,
                                        ::mlir::Value scalar,
                                        ::mlir::Location location,
                                        ::mlir::Value delay);
  ::mlir::FailureOr<::mlir::Value>
  loadCapturedLValue(const CapturedLValue &destination,
                     ::mlir::Location location);
  /// Read the entry `key` of an associative array before a write to part of
  /// it. A nonexistent entry gives the value it is allocated with.
  ::mlir::FailureOr<::mlir::Value> loadAssocEntry(::mlir::Value array,
                                                  ::mlir::Value key,
                                                  ::mlir::Type type,
                                                  ::mlir::Location location,
                                                  bool knownMissing = false);
  /// Whether a stored value may share sequential containers with other
  /// storage. Assignment copies a borrowed value, including containers nested
  /// in fixed aggregates (IEEE 1800-2023 7.6). A write-back rebuilt from the
  /// destination's own value and already copied parts is owned: storing it
  /// keeps the identity of the containers it holds. A value that is built for
  /// the assignment and used nowhere else is new: it needs no copy, but it is
  /// no event if the variable has that value already (9.4.2).
  enum class StoredValue { Borrowed, Owned, New };
  /// Enqueues a nonblocking update of variable storage. A value holding
  /// managed handles inside a struct or fixed array is enqueued as one update
  /// per member or element.
  void enqueueNonblockingStore(::mlir::Value value, ::mlir::Value reference,
                               ::mlir::Value delay, ::mlir::Location location);
  /// The storage reference of a captured member or element of a variable,
  /// reached through fixed positions in structs and arrays, or null.
  ::mlir::Value nonblockingPartReference(const CapturedLValue &captured,
                                         ::mlir::Location location);
  /// The queue, dynamic or associative array that an assignment to
  /// `destination` replaces, or null if that is not one or if no process can
  /// wait for it. This load is no read of the process.
  ::mlir::Value loadAssignedContainer(const CapturedLValue &destination,
                                      ::mlir::Location location);
  /// Whether a real in `value` is a NaN, or null if none can be.
  ::mlir::Value holdsNaN(::mlir::Value value, ::mlir::Location location);
  /// If the assignment being lowered assigns only a part of the container
  /// element `destination`, which holds reals, whether a real in that part is a
  /// NaN. Null otherwise.
  ::mlir::Value assignsPartNaN(const CapturedLValue &destination,
                               ::mlir::Location location);
  ::mlir::LogicalResult writeCapturedLValue(CapturedLValue &destination,
                                            ::mlir::Value value,
                                            bool sourceSigned, bool nonblocking,
                                            ::mlir::Location location,
                                            ::mlir::Value delay = {}) {
    return writeCapturedLValue(destination, value, sourceSigned, nonblocking,
                               location, delay, StoredValue::Borrowed);
  }
  ::mlir::LogicalResult writeCapturedLValue(CapturedLValue &destination,
                                            ::mlir::Value value,
                                            bool sourceSigned, bool nonblocking,
                                            ::mlir::Location location,
                                            ::mlir::Value delay,
                                            StoredValue stored);
  bool haveSameCapturedStorage(const CapturedLValue &lhs,
                               const CapturedLValue &rhs) const;
  void propagateCapturedContainers(const CapturedLValue &source,
                                   CapturedLValue &destination);
  /// Feeds the containers that `leaves` before `index` rebuild into that
  /// leaf, so sibling writes to one container compose in order.
  void
  propagatePreviousContainers(::llvm::MutableArrayRef<CapturedLValue> leaves,
                              size_t index);
  void appendCapturedValues(const CapturedLValue &destination,
                            ::mlir::SmallVectorImpl<::mlir::Value> &values);
  ::mlir::LogicalResult replaceCapturedValues(CapturedLValue &destination,
                                              ::mlir::ValueRange values,
                                              unsigned &next);
  ::mlir::LogicalResult
  withWriteTarget(::mlir::Operation *destination, ::mlir::Value value,
                  ::mlir::Location location,
                  ::llvm::function_ref<::mlir::LogicalResult(CapturedLValue &,
                                                             ::mlir::Value)>
                      write);
  ::mlir::LogicalResult writeLValue(::mlir::Operation *destination,
                                    ::mlir::Value value, bool sourceSigned,
                                    bool nonblocking, ::mlir::Location location,
                                    ::mlir::Value delay = {},
                                    StoredValue stored = StoredValue::Borrowed);
  ::mlir::FailureOr<::mlir::Value> lowerUnary(semantic::SVUnaryExpressionOp op);
  ::mlir::FailureOr<::mlir::Value>
  incrementOrDecrement(::mlir::Value oldValue, ::mlir::Type destinationType,
                       bool increment, bool isSigned,
                       ::mlir::Location location);
  ::mlir::FailureOr<::mlir::Value>
  lowerBinary(semantic::SVBinaryExpressionOp op);
  ::mlir::FailureOr<::mlir::Value>
  lowerConditionalExpression(semantic::SVConditionalExpressionOp op,
                             ::mlir::Type contextType = {});
  ::mlir::FailureOr<::mlir::Value>
  conditionalPredicate(::mlir::Value value, ::mlir::Location location);
  ::mlir::FailureOr<::mlir::Value>
  conditionalEqual(::mlir::Value lhs, ::mlir::Value rhs, ::mlir::Type type,
                   ::mlir::Location location, bool caseEquality = false);
  enum class ArrayEquality { Case, Logical, Conditional };
  ::mlir::FailureOr<::mlir::Value> compareFixedArrays(::mlir::Value lhs,
                                                      ::mlir::Value rhs,
                                                      ::mlir::Location location,
                                                      ArrayEquality kind);
  ::mlir::FailureOr<::mlir::Value> logicalEqual(::mlir::Value lhs,
                                                ::mlir::Value rhs,
                                                ::mlir::Type type,
                                                ::mlir::Location location);
  ::mlir::FailureOr<::mlir::Value>
  mergeConditionalValues(::mlir::Value condition, ::mlir::Value trueValue,
                         ::mlir::Value falseValue, ::mlir::Type type,
                         ::mlir::Location location);
  ::mlir::FailureOr<::mlir::Value>
  lowerInside(semantic::SVInsideExpressionOp op);
  /// Loops over the elements of a dynamic array, queue or associative array.
  /// `body` gets the index of an element and the carried values, and returns
  /// the next ones. Returns those after the last element.
  ::mlir::FailureOr<::mlir::SmallVector<::mlir::Value>>
  lowerElementLoop(::mlir::Value collection, ::mlir::ValueRange initial,
                   ::mlir::Location location,
                   ::llvm::function_ref<
                       ::mlir::FailureOr<::mlir::SmallVector<::mlir::Value>>(
                           ::mlir::Value index, ::mlir::ValueRange carried)>
                       body);
  /// Visits the singular values of a member of a set, descending through every
  /// dimension of an array (IEEE 1800-2023 11.4.13). `body` gets the
  /// accumulated value and a singular value, and returns the next accumulated
  /// value. Returns the last one.
  ::mlir::FailureOr<::mlir::Value>
  foldSingularValues(::mlir::Value member, ::mlir::Value initial,
                     ::mlir::Location location,
                     ::llvm::function_ref<::mlir::FailureOr<::mlir::Value>(
                         ::mlir::Value accumulated, ::mlir::Value value)>
                         body);
  /// The value bits of a packed element, and a mask of its X and Z bits, null
  /// for a two-state one.
  ::mlir::FailureOr<std::pair<::mlir::Value, ::mlir::Value>>
  elementPlanes(::mlir::Value element, ::mlir::Location location);
  ::mlir::Value readElement(::mlir::Value collection, ::mlir::Value index,
                            ::mlir::Location location);
  /// Whether a two-state value with a mask of its X and Z bits matches an
  /// element of an array (IEEE 1800-2023 11.4.13), or with `possible` whether
  /// it matches one or the comparison with one is X.
  ::mlir::FailureOr<::mlir::Value>
  lowerSequenceMatch(::mlir::Value value, ::mlir::Value unknown,
                     ::mlir::Value collection, bool signExtend, bool possible,
                     ::mlir::Location location);
  /// The [low, high] bounds of a tolerance range, possibly descending.
  ::mlir::FailureOr<std::pair<::mlir::Value, ::mlir::Value>>
  lowerToleranceBounds(semantic::SVValueRangeExpressionOp range,
                       ::mlir::Location location);
  /// The same bounds for the operands of a tolerance range of \p kind.
  ::mlir::FailureOr<std::pair<::mlir::Value, ::mlir::Value>>
  lowerToleranceBounds(::mlir::Operation *centerNode,
                       ::mlir::Operation *toleranceNode,
                       semantic::SVValueRangeKind kind,
                       ::mlir::Location location);
  /// The bounds of a covergroup tolerance range in ascending order. An X or Z
  /// bit in either operand makes both bounds X, in two-state execution too.
  ::mlir::FailureOr<std::pair<::mlir::Value, ::mlir::Value>>
  lowerCoverageToleranceBounds(::mlir::Operation *centerNode,
                               ::mlir::Operation *toleranceNode,
                               semantic::SVValueRangeKind kind);
  ::mlir::FailureOr<::mlir::Value> lowerCall(semantic::SVCallExpressionOp op);
  /// Returns the variable expression an output or inout actual names, looking
  /// through the importer's `actual = <empty argument>` copy-out form.
  ::mlir::Operation *getCopyOutActual(::mlir::Operation *actual);
  /// The value that a call or an assignment inside an actual had when the
  /// actual was evaluated on entry, for the evaluation on return.
  struct ActualSelector {
    ::mlir::Operation *expression;
    ::mlir::Value evaluated;
    ::mlir::Value result;
  };
  using ActualSelectors = ::llvm::SmallVector<ActualSelector, 0>;
  /// Reads an inout actual on entry and converts it to the formal's type.
  ::mlir::FailureOr<::mlir::Value> copyInFromActual(::mlir::Operation *actual,
                                                    ::mlir::Type formalType,
                                                    bool formalSigned,
                                                    ActualSelectors &selectors,
                                                    ::mlir::Location location);
  /// Collects what `actual` must evaluate once; its increments only where the
  /// evaluation on entry performs them.
  ::mlir::LogicalResult prepareActualSelectors(::mlir::Operation *actual,
                                               bool increments,
                                               ActualSelectors &selectors,
                                               ::mlir::Location location);
  ::mlir::FailureOr<::mlir::Value>
  lowerActualSelector(const ActualSelector &selector);
  /// Assigns a returned output or inout formal to its actual. `scopeObject`
  /// is the receiver a defaulted actual is evaluated against.
  ::mlir::LogicalResult
  copyOutToActual(::mlir::Operation *actual, ::mlir::Value scopeObject,
                  ::mlir::Value value, bool formalSigned,
                  ::mlir::ArrayRef<ActualSelector> selectors,
                  ::mlir::Location location, bool unpackDPIArray = false);
  ::mlir::FailureOr<::mlir::Value>
  lowerNewCovergroup(semantic::SVNewCovergroupExpressionOp op,
                     semantic::SVCovergroupTypeOp covergroup = {},
                     bool dispatchInheritance = true);
  ::mlir::FailureOr<::mlir::Value>
  lowerCovergroupCall(semantic::SVCallExpressionOp op,
                      semantic::SVCovergroupTypeOp covergroup);
  ::mlir::FailureOr<std::optional<CapturedLValue>>
  captureCovergroupOption(semantic::SVMemberAccessExpressionOp field,
                          ::mlir::Location location);
  ::mlir::FailureOr<::mlir::Value>
  loadCapturedCovergroupOption(const CapturedLValue &destination,
                               ::mlir::Location location);
  ::mlir::LogicalResult
  storeCapturedCovergroupOption(const CapturedLValue &destination,
                                ::mlir::Value value, bool sourceSigned,
                                ::mlir::Location location);
  ::mlir::LogicalResult enqueueCapturedCovergroupOption(
      const CapturedLValue &destination, ::mlir::Value value,
      ::mlir::Value mask, ::mlir::Value index, bool character,
      ::mlir::Location location, ::mlir::Value delay);
  /// Record an assertion success for assertion coverage when `op` has an
  /// inventoried assertion point.
  void emitAssertionCoverageHit(::mlir::Operation *op,
                                ::mlir::Location location);
  ::mlir::FailureOr<::mlir::Value>
  insertCapturedPackedSlice(const CapturedLValue &selection, ::mlir::Value base,
                            ::mlir::Value replacement,
                            ::mlir::Location location);
  /// Zero or all-ones (in known bits) value of a fixed-bit-layout type.
  ::mlir::FailureOr<::mlir::Value>
  createFixedBitConstant(::mlir::Type type, bool ones,
                         ::mlir::Location location);
  /// Whether the storage of the 2-state bits that `node` selects can hold X or
  /// Z bits: they are a part of an untagged union with 4-state members, or a
  /// ref argument can refer to one (IEEE 1800-2023 6.11.2, 7.3, 13.5.2).
  bool mayHoldUnknownBits(::mlir::Operation *node);
  /// The bits that a write to `target`, a part of a packed value or the value
  /// itself, assigns through a reference whose storage is not known here. Null
  /// where another way to write them suffices.
  ::mlir::FailureOr<::mlir::Value> packedWritePath(const CapturedLValue &target,
                                                   bool nonblocking,
                                                   ::mlir::Location location);
  /// Reference path to the element of the unpacked-array storage `base` at
  /// source index `index`.
  ::mlir::FailureOr<::mlir::Value>
  createAggregateElementPath(const CapturedLValue &base, ::mlir::Value index,
                             ::mlir::Location location);
  ::mlir::FailureOr<::mlir::Value>
  createAggregateElementPath(::mlir::Value reference, ::mlir::Type arrayType,
                             ::mlir::Value index, ::mlir::Location location);
  /// Reference path to member `ordinal` of the aggregate storage `reference`
  /// names, through a class property or another reference path.
  ::mlir::FailureOr<::mlir::Value>
  createAggregateMemberPath(::mlir::Value reference, ::mlir::Type aggregate,
                            unsigned ordinal, ::mlir::Location location);
  /// Reference path to a member or element of a class property, reached
  /// through struct members and array elements, or failure, found before any
  /// operation is created, for another target.
  ::mlir::FailureOr<::mlir::Value>
  nonblockingPropertyPartPath(const CapturedLValue &captured,
                              ::mlir::Location location);
  /// Whether `captured` is a member or element of a class property, reached
  /// through struct members and array elements.
  bool isPropertyPart(const CapturedLValue &captured);
  /// Whether `captured` is a member or element, reached through struct members
  /// and array elements, of a value that one of the reference types `Root`
  /// names.
  template <typename... Root> bool isPartOf(const CapturedLValue &captured);
  /// Reference path to `captured`, for which isPartOf holds.
  ::mlir::FailureOr<::mlir::Value>
  createPartPath(const CapturedLValue &captured, ::mlir::Location location);
  /// Place the written value `patch` of `level`, and the ones of `mask` that
  /// cover it, in a zero value of the storage that holds `level`.
  ::mlir::LogicalResult positionInParent(const CapturedLValue &level,
                                         ::mlir::Value &patch,
                                         ::mlir::Value &mask,
                                         ::mlir::Location location);
  /// The outermost 4-state storage of which a 2-state part holds the target of
  /// a write as a part of its own, or null: reading that part drops the X and Z
  /// bits around the target. `levels` receives the selections from
  /// `destination` up to it. Without such storage, `base` receives the value
  /// that all the selections start from.
  CapturedLValue *
  getUnknownBitsOwner(CapturedLValue &destination,
                      ::mlir::SmallVectorImpl<const CapturedLValue *> &levels,
                      CapturedLValue **base = nullptr);
  /// Set `position` to the low bit of the target within its owner when every
  /// one of `levels` selects one run of bits; it lies outside the owner when an
  /// index selects nothing.
  ::mlir::LogicalResult
  getBitPositionInOwner(::mlir::ArrayRef<const CapturedLValue *> levels,
                        std::optional<::mlir::Value> &position,
                        ::mlir::Location location);
  /// Write `value` through `levels` into the bits of `owner` that it covers.
  ::mlir::LogicalResult
  mergeIntoUnknownBitsOwner(CapturedLValue &owner,
                            ::mlir::ArrayRef<const CapturedLValue *> levels,
                            ::mlir::Value value, ::mlir::Location location);
  /// The class property, or the member or element of one, under
  /// a chain of fixed selections ending at `destination`; `levels` collects
  /// the selections from `destination` upward. Null for any other target.
  const CapturedLValue *getClassBackedSelectionRoot(
      const CapturedLValue &destination,
      ::llvm::SmallVectorImpl<const CapturedLValue *> &levels);
  /// Whether `destination` is a fixed selection of class-backed storage.
  bool isClassBackedSelection(const CapturedLValue &destination);
  /// An i1 that is true when `base` reaches through a missing associative
  /// array entry that only produced a value via a user-specified default
  /// (IEEE 1800-2023 7.8.7, 7.9.11), or a null value when `base` has no
  /// associative ancestor.
  ::mlir::FailureOr<::mlir::Value>
  containerLValueUsesAssocDefault(const CapturedLValue &base,
                                  ::mlir::Location location);
  /// An i1 that is false when an unknown or out-of-range array or queue index
  /// on the way to `destination` selects no storage (IEEE 1800-2023 7.4.5),
  /// or a null value when every index is valid.
  ::mlir::FailureOr<::mlir::Value>
  capturedLValueDenotesStorage(const CapturedLValue &destination,
                               ::mlir::Location location);
  /// The same for a reference through fixed array element views.
  ::mlir::Value referenceDenotesStorage(::mlir::Value reference,
                                        ::mlir::Location location);
  /// An i1 that is true when `index` has no X or Z bit and is in the declared
  /// range of `arrayType`, or a null value when that is not a fixed array.
  ::mlir::Value arrayIndexDenotesStorage(::mlir::Value index,
                                         ::mlir::Type arrayType,
                                         ::mlir::Location location);
  ::mlir::Type bitType(::mlir::Type type, unsigned width);
  /// Whether a write to `selection` of a concatenation can load and store all
  /// operands whole: no bit of a variable stands twice in the concatenation,
  /// and its type keeps the states of every operand.
  bool replacesWholeOperands(const CapturedLValue &selection);
  /// `operand` as a member or element with two states: x and z become 0 when
  /// they are written to it or read from it (IEEE 1800-2023 7.2.1, 10.9).
  CapturedLValue convertToBits(CapturedLValue operand);
  CapturedLValue captureBits(CapturedLValue operand, uint64_t low,
                             unsigned width, ::mlir::Location location);
  /// Whether `captured` is a select of a concatenation, such as `x.o[i]` where
  /// a modport declares `.o({a, b})` (IEEE 1800-2023 25.5.4).
  static bool isConcatenationSelection(const CapturedLValue &captured);
  /// The packed `selection` of `base`, by constant bits or an index.
  CapturedLValue selectCapturedPart(CapturedLValue selection,
                                    CapturedLValue base,
                                    ::mlir::Location location);
  /// The level of `destination` whose variable index names one of the operands
  /// of an assignment pattern, or null.
  static const CapturedLValue *
  findOperandIndex(const CapturedLValue &destination);
  /// `destination` for the case that the index of `level` names the operand
  /// `ordinal`.
  ::mlir::FailureOr<CapturedLValue>
  selectOperand(const CapturedLValue &destination, const CapturedLValue *level,
                unsigned ordinal, ::mlir::Location location);
  /// Writes only the operand that the index of `level` names.
  ::mlir::LogicalResult writeIndexedOperand(
      const CapturedLValue &destination, const CapturedLValue &level,
      ::mlir::Value value, bool sourceSigned, bool nonblocking,
      ::mlir::Location location, ::mlir::Value delay, StoredValue stored);
  /// Enqueue a nonblocking update of a fixed selection of class-backed storage
  /// as a masked merge at commit.
  ::mlir::LogicalResult
  enqueueClassBackedSelectionNBA(CapturedLValue &destination,
                                 ::mlir::Value value, ::mlir::Location location,
                                 ::mlir::Value delay);
  struct CovergroupOptionOwner {
    ::mlir::Operation *receiver;
    ::mlir::Operation *item = nullptr;
    uint64_t itemID = 0;
  };
  ::mlir::FailureOr<std::optional<CovergroupOptionOwner>>
  resolveCovergroupOptionOwner(::mlir::Operation *owner,
                               ::mlir::Location location);
  ::mlir::LogicalResult publishCovergroupTypeOption(
      semantic::SVCovergroupTypeOp covergroup, ::mlir::Operation *item,
      sim::CovergroupInstanceOptionKind kind, ::mlir::Value value,
      bool sourceSigned, ::mlir::Location location);
  ::mlir::FailureOr<std::optional<::mlir::Value>>
  lowerCovergroupOptionRead(semantic::SVMemberAccessExpressionOp op);
  ::mlir::FailureOr<::mlir::Value>
  lowerCovergroupSample(semantic::SVCallExpressionOp op,
                        semantic::SVCovergroupTypeOp covergroup,
                        ::mlir::Value handle, ::mlir::Value classOwner = {},
                        bool dispatchInheritance = true);
  /// While it lives, the unit has the time scale of the scope of `declaration`
  /// instead of its own: an expression of a declaration uses the time unit
  /// where it stands, also in a unit of another module (IEEE
  /// 1800-2023 3.14.2.2).
  struct DeclarationTimeScale {
    DeclarationTimeScale(UnitLowering &lowering,
                         ::mlir::Operation *declaration);
    ~DeclarationTimeScale();
    DeclarationTimeScale(const DeclarationTimeScale &) = delete;
    DeclarationTimeScale &operator=(const DeclarationTimeScale &) = delete;

  private:
    sim::SimFuncOp function;
    ::mlir::IntegerAttr scale;
    ::mlir::IntegerAttr quantum;
  };
  ::mlir::FailureOr<::mlir::Value>
  emitCovergroupSample(semantic::SVCovergroupTypeOp covergroup,
                       ::mlir::Value handle, ::mlir::Value classOwner,
                       ::mlir::Location location,
                       ::mlir::ValueRange defaultValues = {},
                       ::mlir::ArrayRef<int64_t> defaultExpressionIDs = {},
                       ::mlir::ArrayRef<uint32_t> defaultResultOrdinals = {});
  ::mlir::LogicalResult deferCovergroupClockingSampler(
      semantic::SVNewCovergroupExpressionOp construct,
      semantic::SVCovergroupTypeOp covergroup, ::mlir::Value handle);
  ::mlir::LogicalResult deferCovergroupBlockEventSampler(
      semantic::SVNewCovergroupExpressionOp construct,
      semantic::SVCovergroupTypeOp covergroup, ::mlir::Value handle);
  semantic::SVCovergroupTypeOp
  findSemanticCovergroup(::mlir::Operation *operation);
  using ArrayOrderPredicate =
      ::llvm::function_ref<::mlir::FailureOr<::mlir::Value>(::mlir::Value,
                                                            ::mlir::Value)>;
  ::mlir::LogicalResult sortSmallArray(::mlir::Value receiver,
                                       ::mlir::Value keys, ::mlir::Value size,
                                       ::mlir::Type keyType,
                                       ArrayOrderPredicate precedes,
                                       ::mlir::Location location);
  ::mlir::FailureOr<::mlir::Value>
  mergeArraySortOrder(::mlir::Value keys, ::mlir::Value size,
                      ::mlir::Type keyType, ArrayOrderPredicate precedes,
                      ::mlir::Location location);
  void applyArraySortOrder(::mlir::Value receiver, ::mlir::Value order,
                           ::mlir::Value size, ::mlir::Location location);
  ::mlir::LogicalResult
  lookupUniqueHashKey(::mlir::Value seen, ::mlir::Value key,
                      ::mlir::Value candidate, ::mlir::Value inputIndex,
                      ::mlir::Block *append, ::mlir::Block *outerStep,
                      ::mlir::Location location);
  ::mlir::FailureOr<::mlir::Value>
  lowerArrayMethod(semantic::SVCallExpressionOp op,
                   ::mlir::Value receiverOverride = {},
                   ::mlir::Value iteratorKeys = {});
  ::mlir::FailureOr<::mlir::Value>
  lowerAssociativeArrayMethod(semantic::SVCallExpressionOp op);
  ::mlir::FailureOr<::mlir::Value>
  lowerNewClass(semantic::SVNewClassExpressionOp op);
  // The owning call runs the hooks and provides the element plan's stream
  // and mode masks. Its candidate is written through a temporary reference.
  struct RandomElementBindings {
    ::mlir::Value destination;
    ::mlir::Value stateReference;
    ::mlir::Value increment;
    ::mlir::Value propertyMode;
    ::mlir::Value constraintMode;
  };
  ::mlir::FailureOr<::mlir::Value>
  lowerRandomize(semantic::SVCallExpressionOp op,
                 ::mlir::Value receiverOverride = {});
  ::mlir::FailureOr<::mlir::Value>
  lowerRandomize(semantic::SVCallExpressionOp op,
                 ::mlir::Value receiverOverride,
                 const RandomElementBindings *elementBindings);
  ::mlir::FailureOr<::mlir::Value>
  lowerSystemCall(semantic::SVCallExpressionOp op);
  ::mlir::FailureOr<::mlir::Value>
  lowerSystemCallBody(semantic::SVCallExpressionOp op);
  ::mlir::FailureOr<::mlir::Value>
  lowerUserSystemTask(semantic::SVCallExpressionOp op);
  ::mlir::FailureOr<::mlir::Value>
  lowerSampledValue(::mlir::Operation *expression, ::mlir::Location location,
                    bool allowString = false, bool allowAnySampled = false);
  ::mlir::FailureOr<::mlir::Value>
  lowerAlternateClockSample(::mlir::Operation *expression,
                            ::mlir::Operation *gateExpression,
                            ::mlir::Operation *clock, uint64_t depth,
                            uint64_t age, ::mlir::Location location);
  /// The capture attributes of `value` when it is a descriptor-bound signal
  /// argument of this unit, which a clocked sampler can also capture.
  ::mlir::DictionaryAttr getSignalCapture(::mlir::Value value);
  struct StaticClockedSubelement {
    ::mlir::Operation *root;
    ::llvm::SmallVector<int64_t, 4> ordinals;
    ::mlir::Type leafType;
  };
  static bool isClockedSampleLeafType(::mlir::Type type);
  static bool isClockedSampleSupportedType(::mlir::Type type,
                                           unsigned maxLeaves = 1024);
  static ::mlir::FailureOr<::mlir::Value> emitClockedSampleRead(
      ::mlir::OpBuilder &builder, ::mlir::Location location,
      ::mlir::Value context, ::mlir::Type type, ::llvm::StringRef identity,
      uint64_t rootID, uint64_t depth, uint64_t age,
      ::llvm::SmallVectorImpl<unsigned> &path, bool strictlyPrior = false);
  static ::mlir::LogicalResult
  emitClockedSampleUpdate(::mlir::OpBuilder &builder, ::mlir::Location location,
                          ::mlir::Value context, ::mlir::Value current,
                          ::mlir::Value gate, ::llvm::StringRef identity,
                          uint64_t rootID, uint64_t depth,
                          ::llvm::SmallVectorImpl<unsigned> &path);
  std::optional<StaticClockedSubelement>
  extractStaticClockedSubelement(::mlir::Operation *expression);
  bool canBindStaticObserver(::mlir::Operation *operand);
  ::mlir::FailureOr<sim::SimObserverBindOp>
  combineConditionObservers(sim::SimObserverBindOp first,
                            sim::SimObserverBindOp second,
                            ::mlir::Location location);
  struct HistoryFailure {
    bool differentGates = false;
    ::llvm::StringRef variable;
  };
  bool canLowerClockedHistory(::mlir::Operation *expression,
                              ::mlir::Operation *gateExpression,
                              ::mlir::Operation *clock, HistoryFailure &reason);
  ::mlir::FailureOr<::mlir::Value>
  lowerClockedHistory(::mlir::Operation *expression,
                      ::mlir::Operation *gateExpression,
                      ::mlir::Operation *clock, uint64_t depth, uint64_t age,
                      ::mlir::Location location);
  ::mlir::FailureOr<::mlir::Value>
  lowerSampledRead(::mlir::Operation *operand, ::mlir::Location location,
                   ::mlir::Value source = {}, ::mlir::DictionaryAttr read = {});
  ::mlir::FailureOr<::mlir::Value>
  emitSampleExternalDefault(::mlir::OpBuilder &targetBuilder,
                            ::mlir::Value context,
                            ::mlir::DictionaryAttr read,
                            ::mlir::Location location);
  struct SampledDynamicSource {
    uint64_t siteID;
    std::string key;
    ::mlir::Type type;
  };
  /// Prepares the helper sampler for a packed expression reading a dynamic
  /// container and returns its sample site, plan key, and normalized type.
  ::mlir::FailureOr<SampledDynamicSource>
  prepareSampledDynamicSampler(::mlir::Operation *expression);
  /// IEEE 1800-2023 16.5.1: the sampled value of a packed expression that
  /// reads a dynamic container, which the Preponed snapshot does not hold.
  ::mlir::FailureOr<::mlir::Value>
  lowerSampledDynamicValue(::mlir::Operation *expression);
  /// The helper that keeps an observer's value at the end of every time step
  /// in which it changes, created once per evaluator and captures; returns
  /// its sample site and sets `key` to its plan key.
  ::mlir::FailureOr<uint64_t> getSampledDynamicSampler(
      ::mlir::Location location, sim::ObserverType observerType,
      ::mlir::FlatSymbolRefAttr evaluator, ::mlir::IntegerAttr captureCount,
      ::mlir::ArrayRef<::mlir::Value> values,
      ::mlir::ArrayRef<::mlir::DictionaryAttr> valueAttrs, std::string &key);
  /// The part of a clock signal that a clocking event selects: an element of an
  /// unpacked signal, and one bit of it.
  struct ClockSelection {
    ::llvm::SmallVector<int64_t> elements;
    std::optional<uint64_t> bit;
  };
  static ClockSelection getClockSelection(::mlir::Operation *op,
                                          ::llvm::StringRef elementsName,
                                          ::llvm::StringRef bitName);
  static ::mlir::Value selectClock(::mlir::OpBuilder &builder,
                                   ::mlir::Location location,
                                   ::mlir::Value clock,
                                   const ClockSelection &selection);
  /// The edge that a clocking input skew names, of the signal of the clocking
  /// event or of a part of it, where that event is at another edge.
  struct ClockingSkewEdge {
    ::mlir::Value clock;
    uint64_t descriptor;
    sim::EdgeKind edge;
    ClockSelection selection;
  };
  ::mlir::FailureOr<::mlir::Value> lowerClockingInputSample(
      ::mlir::Value source, uint64_t sourceDescriptor, ::mlir::Value clock,
      uint64_t clockDescriptor, sim::EdgeKind edge, bool oneStep,
      uint64_t skewTicks, ::mlir::Location location,
      ::mlir::Value sourceObserver = {}, ::mlir::Value primaryObserver = {},
      ::mlir::Value conditionObserver = {}, ::mlir::Value publication = {},
      uint64_t publicationDescriptor = 0, bool dynamicSource = false,
      std::optional<ClockingSkewEdge> skewEdge = std::nullopt);
  ::mlir::FailureOr<::mlir::Value>
  lowerArrayQuerySystemCall(semantic::SVCallExpressionOp op);
  ::mlir::FailureOr<::mlir::Value>
  lowerDisplaySystemCall(semantic::SVCallExpressionOp op);
  ::mlir::FailureOr<LoweredOutputList>
  lowerOutputListItems(::mlir::ArrayRef<::mlir::Operation *> operations,
                       bool interpretLiteralsAsFormats,
                       std::optional<unsigned> designatedFormat = std::nullopt,
                       ::mlir::ArrayRef<char> initialConversions = {});
  ::mlir::FailureOr<::mlir::Value>
  lowerEnumFormatName(::mlir::Value receiver, ::mlir::ArrayAttr values,
                      ::mlir::ArrayAttr names, ::mlir::Location location);
  ::mlir::FailureOr<::mlir::Value>
  lowerStringFormatSystemCall(semantic::SVCallExpressionOp op);
  /// Whether `type` is a dynamic array or queue of byte, which formatted
  /// output reads and writes as text (IEEE 1800-2023 21.2.1.7, 21.3.3).
  static bool isByteContainerType(::mlir::Type type);
  /// Whether `type` is an unpacked array of byte: fixed-size, dynamic, or a
  /// queue.
  static bool isByteArrayType(::mlir::Type type);
  /// The text of an unpacked array of byte, from its left bound to its right
  /// bound (IEEE 1800-2023 21.2.1.7). Scan input retains its NUL bytes.
  /// Fails without a diagnostic when `value` is not a byte array.
  ::mlir::FailureOr<::mlir::Value>
  lowerByteArrayString(::mlir::Value value, ::mlir::Location location,
                       bool preserveNulls = false);
  /// A new dynamic array with the elements of the unpacked array `array`.
  ::mlir::FailureOr<::mlir::Value>
  copyToDynamicArray(::mlir::Value array, ::mlir::Location location);
  /// lowerByteArrayString for a dynamic array or queue, which the runtime
  /// renders in one pass.
  ::mlir::FailureOr<::mlir::Value>
  lowerByteContainerString(::mlir::Value container, ::mlir::Location location);
  /// Convert text to an $sformat or $swrite destination, or to a %s scan
  /// destination, of type `destinationType` by string literal assignment
  /// rules (5.9).
  ::mlir::FailureOr<::mlir::Value>
  lowerFormattedResult(::mlir::Value text, ::mlir::Type destinationType,
                       ::mlir::Location location);
  ::mlir::FailureOr<::mlir::Value>
  lowerDumpSystemCall(semantic::SVCallExpressionOp op);
  ::mlir::FailureOr<::mlir::Value>
  lowerFileSystemCall(semantic::SVCallExpressionOp op);
  ::mlir::FailureOr<::mlir::Value>
  lowerPlusargSystemCall(semantic::SVCallExpressionOp op);
  ::mlir::FailureOr<::mlir::Value>
  lowerPlaSystemCall(semantic::SVCallExpressionOp op);
  ::mlir::FailureOr<::mlir::Value>
  lowerScanSystemCall(semantic::SVCallExpressionOp op);
  ::mlir::FailureOr<::mlir::Value>
  lowerRealConversionSystemCall(semantic::SVCallExpressionOp op);
  ::mlir::FailureOr<::mlir::Value>
  lowerRealMathSystemCall(semantic::SVCallExpressionOp op);
  ::mlir::LogicalResult initializeObjectRandomStream(::mlir::Value object,
                                                     ::mlir::Location location);
  ::mlir::LogicalResult lowerPortConnection(semantic::SVPortConnectionOp op);

  ::mlir::LogicalResult lowerStatement(::mlir::Operation *op);
  ::mlir::LogicalResult lowerStatementBody(::mlir::Operation *op);
  ::mlir::LogicalResult
  lowerSequence(::mlir::ArrayRef<::mlir::Operation *> operations);
  ::mlir::LogicalResult
  lowerPrimitive(::mlir::StringRef name,
                 ::mlir::ArrayRef<::mlir::Operation *> operations,
                 ::mlir::Value previousUdpInputs = {},
                 ::mlir::Value *nextUdpInputs = nullptr,
                 ::mlir::Value previousUdpState = {},
                 ::mlir::Value *nextUdpState = nullptr);
  /// Whether this driver belongs to a net declared with a delay
  /// (IEEE 1800-2023 28.16).
  bool drivesDelayedNet(::mlir::Value driver);
  /// Binds the targets to the drivers of the low (0) or high (1) strength bank.
  /// Returns false if this unit has none.
  bool selectStrengthBank(unsigned bank);
  /// Whether this unit schedules its drives after a delay.
  bool schedulesDrives();
  /// The rise, fall and turn-off delays of this unit.
  ::mlir::FailureOr<std::array<::mlir::Value, 3>>
  lowerDriveDelays(::mlir::Location location);
  /// Schedules the drives of both banks of one net driver as one. `transition`
  /// is their logical value.
  ::mlir::LogicalResult
  driveStrengthPair(std::array<CapturedLValue, 2> &targets,
                    std::array<::mlir::Value, 2> values,
                    ::mlir::Value transition,
                    const std::array<::mlir::Value, 3> &delays,
                    ::mlir::Location location);
  /// Evaluates the value of a driver, and its mask if it is needed.
  ::mlir::FailureOr<::mlir::Value>
  lowerHighZValue(semantic::SVHighZValueExpressionOp op);
  ::mlir::FailureOr<::mlir::Value>
  lowerHighZReference(semantic::SVHighZReferenceExpressionOp op);
  /// Writes `value` to the target that `capture` captures. Its drivers have two
  /// banks, and the bits in `highZMask` are released (6.6.1).
  ::mlir::LogicalResult writeHighZDriver(
      ::llvm::function_ref<::mlir::FailureOr<CapturedLValue>()> capture,
      ::mlir::Value value, ::mlir::Location location);
  static bool namesDriver(const CapturedLValue &target);
  /// Schedules the drives of the nets that the targets name.
  ::mlir::LogicalResult
  scheduleHighZDriver(std::array<CapturedLValue, 2> &targets,
                      std::array<::mlir::Value, 2> values,
                      ::mlir::Value transition,
                      const std::array<::mlir::Value, 3> &delays,
                      ::mlir::Location location);
  /// Drive one primitive output terminal, marking the drive of a VPI-writable
  /// gate without delays with its inertial site.
  ::mlir::LogicalResult writeGateOutput(::mlir::Operation *output,
                                        ::mlir::Value value,
                                        std::optional<uint32_t> bank);
  /// The arguments that a deferred assertion's action passes by value, each
  /// evaluated now.
  ::mlir::LogicalResult captureReportArguments(
      semantic::SVCallExpressionOp call,
      ::llvm::SmallVectorImpl<std::pair<::mlir::Operation *, ::mlir::Value>>
          &captures);
  ::mlir::LogicalResult
  lowerImmediateAssertion(semantic::SVImmediateAssertionStatementOp op);
  ::mlir::LogicalResult
  lowerConcurrentAssertion(semantic::SVConcurrentAssertionStatementOp op);
  /// `useAutomaton` runs the property through PropertyAutomaton instead of the
  /// bounded monitor. `automatonTooLarge` tells after a failure whether only
  /// the size of the property kept the automaton from it.
  ::mlir::LogicalResult
  lowerConcurrentAssertionImpl(semantic::SVConcurrentAssertionStatementOp op,
                               bool useAutomaton,
                               bool *automatonTooLarge = nullptr);
  ::mlir::LogicalResult lowerGlobalFutureAssertionResolver(
      semantic::SVConcurrentAssertionStatementOp op);
  ::mlir::LogicalResult
  lowerSequenceEndpointMonitor(::mlir::ArrayRef<::mlir::Operation *> roots);
  /// The default fail action of the assertion, expect, or wait_order
  /// statement `source`: a call to $error naming `description` (IEEE
  /// 1800-2023 20.10).
  ::mlir::LogicalResult
  emitDefaultAssertionFailure(::mlir::Operation *source,
                              ::mlir::Location location,
                              ::llvm::StringRef description);
  /// The authored hierarchical name of the innermost named scope enclosing
  /// `op`: a named block, or the procedure, subroutine, or instance
  /// containing it.
  ::mlir::StringAttr getLexicalScope(::mlir::Operation *op);
  /// The authored hierarchical name of the code unit being lowered, the
  /// scope user output names where a call has no recorded lexical scope.
  ::mlir::StringAttr getUnitDisplayScope();
  /// The lexical scope of an outlined branch, whose clone has no semantic
  /// ancestors in this function.
  ::mlir::StringAttr outlinedLexicalScope;
  ::mlir::StringAttr unitDisplayScope;
  ::mlir::LogicalResult emitRuntimeFatal(::mlir::Location location,
                                         ::mlir::StringRef message);
  void emitRuntimeWarning(::mlir::Location location, ::mlir::StringRef message);
  void emitRuntimeError(::mlir::Location location, ::mlir::StringRef message);
  void emitRuntimeMessage(::mlir::Location location, ::mlir::StringRef severity,
                          ::mlir::StringRef message);
  ::mlir::LogicalResult lowerConditional(semantic::SVConditionalStatementOp op);
  ::mlir::LogicalResult
  lowerQualifiedConditional(semantic::SVConditionalStatementOp op);
  ::mlir::LogicalResult lowerCase(semantic::SVCaseStatementOp op);
  ::mlir::LogicalResult lowerPatternCase(semantic::SVPatternCaseStatementOp op);
  ::mlir::LogicalResult lowerRandCase(semantic::SVRandCaseStatementOp op);
  ::mlir::Value emitRandomBounded(::mlir::Value bound,
                                  ::mlir::Location location);
  ::mlir::LogicalResult
  lowerRandSequence(semantic::SVRandSequenceStatementOp op);
  struct RecursiveProductionBody;
  struct RandJoinStream;
  /// Lower one activation of `production`. Without `body` or `stream`, the
  /// production is expanded at the call site. With `body`, this emits the
  /// single body of a recursive production, whose formals and result live in
  /// that body's slots. With `stream`, the production's prologue runs here
  /// and each item of its selected rule becomes a step of a rand join.
  ::mlir::LogicalResult
  lowerRandSequenceProduction(semantic::SVFrozenRandSeqProductionOp production,
                              ::mlir::ArrayRef<::mlir::Operation *> actuals,
                              ::mlir::Value resultReference = {},
                              RecursiveProductionBody *body = nullptr,
                              RandJoinStream *stream = nullptr);
  ::mlir::FailureOr<RecursiveProductionBody *>
  getRecursiveProductionBody(semantic::SVFrozenRandSeqProductionOp production,
                             ::mlir::Location location);
  ::mlir::LogicalResult
  lowerRecursiveProductionCall(semantic::SVFrozenRandSeqProductionOp production,
                               ::mlir::ArrayRef<::mlir::Operation *> actuals,
                               ::mlir::Value resultReference);
  ::mlir::Value allocateRandSequenceSlot(::mlir::Type type,
                                         ::mlir::Location location);
  ::mlir::Value createRandSequenceStack(::mlir::Type element,
                                        ::mlir::Location location);
  ::mlir::Value readRandSequenceAlias(::mlir::Value stack,
                                      ::mlir::Location location);
  void popRandSequenceAlias(::mlir::Value stack, ::mlir::Location location);
  /// After a randsequence with recursive bodies or rand join steps is
  /// emitted, rematerialize or move to slots the values that a dispatch
  /// leaves undominated or a reentering call would clobber, and save each
  /// reentered frame's slots around the call.
  ::mlir::LogicalResult repairRandSequenceFrames(::mlir::Block *first,
                                                 ::mlir::Location location);
  ::mlir::LogicalResult
  lowerRandSequenceProductionItem(semantic::SVProdItemOp item);
  ::mlir::LogicalResult lowerRandSequenceNode(::mlir::Operation *node);
  ::mlir::FailureOr<::mlir::Value>
  lowerPattern(::mlir::Value input, ::mlir::Operation *pattern,
               semantic::SVCaseCondition condition,
               ::llvm::StringMap<::mlir::Value> *captures = nullptr);
  ::mlir::FailureOr<::mlir::Value>
  lowerCaseLabel(::mlir::Value selector, ::mlir::Type selectorType,
                 ::mlir::Operation *selectorNode, ::mlir::Operation *label,
                 semantic::SVCaseCondition condition);
  void emitQualifierWarning(::mlir::Operation *statement,
                            ::mlir::Location location,
                            semantic::SVUniquePriorityCheck qualifier,
                            ::mlir::StringRef statementKind,
                            ::mlir::StringRef reason);
  ::mlir::LogicalResult lowerWhile(::mlir::Operation *op);
  ::mlir::LogicalResult lowerDoWhile(::mlir::Operation *op);
  ::mlir::LogicalResult lowerFor(semantic::SVForLoopStatementOp op);
  ::mlir::LogicalResult lowerForever(::mlir::Operation *op);
  ::mlir::LogicalResult lowerForeach(semantic::SVForeachLoopStatementOp op);
  ::mlir::LogicalResult lowerRepeat(::mlir::Operation *op);
  ::mlir::LogicalResult lowerFork(semantic::SVBlockStatementOp op);
  ::mlir::LogicalResult lowerBlock(semantic::SVBlockStatementOp op);
  ::mlir::LogicalResult lowerDisable(semantic::SVDisableStatementOp op);
  /// Adds what an outlined fork branch reads to the implicit event list being
  /// collected, named in this process (IEEE 1800-2023 9.4.2.2).
  ::mlir::LogicalResult
  addBranchDependencies(UnitLowering &nested,
                        ::mlir::ArrayRef<::mlir::Value> captures,
                        const ::llvm::SetVector<::mlir::Value> &dependencies,
                        const ::llvm::DenseSet<::mlir::Value> &branchLocals,
                        ::mlir::Location location);
  ::mlir::FailureOr<
      std::pair<sim::SimFuncOp, ::mlir::SmallVector<::mlir::Value>>>
  outlineForkBranch(
      ::mlir::Operation *branch, uint64_t forkNode, unsigned branchIndex,
      std::optional<sim::EventRegion> fixedRegion,
      bool captureReferences = false,
      ::mlir::ArrayRef<std::pair<::mlir::Operation *, ::mlir::Value>>
          expressionCaptures = {},
      ::mlir::ArrayRef<std::pair<::mlir::Operation *, ::mlir::Value>>
          globalFutureCurrentCaptures = {},
      ::mlir::ArrayRef<std::pair<::llvm::StringRef, ::mlir::Value>>
          explicitCaptures = {},
      MonitorWait *outlinedMonitorWait = nullptr);
  /// Record that `thread` runs the source statement `source`: a branch of a
  /// fork or the action block of an assertion. The declarations in it keep
  /// their lexical owner. Helpers that are outlined for other reasons are no
  /// threads of the source.
  void recordThreadOrigin(sim::SimFuncOp thread, mlir::Operation *source);
  /// Outlines the display of `call` into a Postponed process. With `epoch` it
  /// writes to the channels `descriptor` named at that `file.epoch`.
  ::mlir::FailureOr<
      std::pair<sim::SimFuncOp, ::mlir::SmallVector<::mlir::Value>>>
  outlinePostponedDisplay(semantic::SVCallExpressionOp call,
                          ::mlir::StringRef immediateName, bool persistent,
                          ::mlir::Value descriptor, ::mlir::Value epoch);
  ::mlir::FailureOr<
      std::pair<sim::SimFuncOp, ::mlir::SmallVector<::mlir::Value>>>
  outlineAsyncPla(semantic::SVCallExpressionOp call,
                  ::mlir::StringRef synchronousName);
  /// The default of a variable of `type` whose declaration has initializers,
  /// without the containers, events and strings that they replace.
  ::mlir::Value createDefaultBeforeInitializers(
      semantic::SVVariableDeclStatementOp declaration, ::mlir::Type type,
      ::mlir::Location location);
  ::mlir::LogicalResult
  lowerVariableDeclaration(semantic::SVVariableDeclStatementOp op);
  ::mlir::LogicalResult lowerTiming(::mlir::Operation *control,
                                    ::mlir::Operation *statement);
  ::mlir::LogicalResult
  emitEventSuspend(::mlir::Operation *control, ::mlir::Block *continuation,
                   ::mlir::ValueRange continuationOperands = {});
  /// The endpoint event of a sequence instance used as a procedural event or
  /// through `.triggered` (IEEE 1800-2023 9.4.2.4, 16.13.6), or null when
  /// `expression` is not such an instance.
  ::mlir::FailureOr<::mlir::Value>
  lowerSequenceEndpoint(::mlir::Operation *expression);
  /// Lowers the expression an event control watches, as an lvalue handle when
  /// `lvalue`: a net this process also drives is watched through its net
  /// view, not the process's own driver (IEEE 1800-2023 9.4.2, 6.6).
  ::mlir::FailureOr<::mlir::Value>
  lowerWatchedHandle(::mlir::Operation *expression, bool lvalue);
  ::mlir::LogicalResult
  emitRepeatedEventSuspend(::mlir::Operation *control,
                           ::mlir::Block *continuation,
                           ::mlir::ValueRange continuationOperands = {});
  /// Collects an event list's members; true when any needs a computed
  /// observer rather than a direct signal-edge wait.
  ::mlir::FailureOr<bool> classifyEventList(
      semantic::SVEventListControlOp list,
      ::llvm::SmallVectorImpl<semantic::SVSignalEventControlOp> &events);
  /// Whether the runtime records every occurrence of `event`: a packed
  /// signal the wait watches directly, without `iff`.
  bool isCountedSignalEvent(semantic::SVSignalEventControlOp event);
  /// Whether `expression` reads an instance class property, which lives in
  /// an object and is watched through its managed field (IEEE 1800-2023 8.4).
  bool readsInstanceProperty(::mlir::Operation *expression);
  /// Waits for `count` occurrences of the OR'd `events` of the repeat event
  /// control `control`, counting each one the runtime recorded.
  ::mlir::LogicalResult emitCountedEventSuspend(
      ::mlir::Operation *control,
      ::llvm::ArrayRef<semantic::SVSignalEventControlOp> events,
      ::mlir::Value count, ::mlir::Location location,
      ::mlir::Block *continuation, ::mlir::ValueRange continuationOperands);
  ::mlir::FailureOr<::mlir::Value>
  lowerRepeatedEventCount(::mlir::Operation *control);
  /// Lowers a repeat count to i64, mapping an unknown or high-impedance count
  /// to zero (IEEE 1800-2023 12.7.2, 9.4.5).
  ::mlir::FailureOr<::mlir::Value> lowerRepeatCount(::mlir::Operation *count);
  /// Write the `count` elements of `updated` from index `first` on to `target`,
  /// one by one, and leave the other elements alone.
  ::mlir::LogicalResult
  writeStreamingRange(const CapturedLValue &target, ::mlir::Value updated,
                      ::mlir::Value count, ::mlir::Value first,
                      ::mlir::Value ascends, ::mlir::Location location);
  ::mlir::LogicalResult
  emitStreamingRangeNBA(const CapturedLValue &target, ::mlir::Value values,
                        ::mlir::Value first, ::mlir::Value ascends,
                        ::mlir::Value delay, ::mlir::Location location);
  ::mlir::LogicalResult
  emitDeferredNBAEvent(semantic::SVAssignmentExpressionOp assignment,
                       ::mlir::Operation *control, CapturedLValue target,
                       ::mlir::Value value, ::mlir::Location location);
  /// A value evaluated when a deferred event action is encountered.
  struct DeferredPayload {
    ::mlir::Value value;
    sim::CaptureKind kind;
    bool retainReference;
  };
  /// Performs `action` once `control` occurs, without blocking the caller
  /// (IEEE 1800-2023 9.4.5, 15.5.1). `owner` carries the prepared code-unit
  /// identity, and `payload` is evaluated now and handed to `action`, which
  /// runs in the deferred process, or in the caller when a repeat count is
  /// not positive.
  ::mlir::LogicalResult emitDeferredEventAction(
      ::mlir::Operation *owner, ::mlir::Operation *control,
      ::llvm::ArrayRef<DeferredPayload> payload, ::mlir::Location location,
      ::llvm::function_ref<::mlir::LogicalResult(UnitLowering &,
                                                 ::mlir::ValueRange)>
          action);
  ::mlir::LogicalResult emitDetachedAction(
      ::mlir::Operation *owner, ::mlir::Operation *control, ::mlir::Value delay,
      ::llvm::ArrayRef<DeferredPayload> payload, ::mlir::Location location,
      ::llvm::function_ref<::mlir::LogicalResult(UnitLowering &,
                                                 ::mlir::ValueRange)>
          action,
      ::mlir::Value *process);
  /// The same after `delay`, with the bindings that `source` uses. Returns the
  /// deferred process.
  ::mlir::FailureOr<::mlir::Value> emitDelayedAction(
      ::mlir::Operation *owner, ::mlir::Value delay, ::mlir::Operation *source,
      ::llvm::ArrayRef<DeferredPayload> payload, ::mlir::Location location,
      ::llvm::function_ref<::mlir::LogicalResult(UnitLowering &,
                                                 ::mlir::ValueRange)>
          action);
  /// Performs `update` of `value` after the delay of this continuous assignment
  /// unless another value replaces it before (IEEE 1800-2023 10.3.3).
  ::mlir::LogicalResult emitDelayedContinuousAssignment(
      semantic::SVAssignmentExpressionOp assignment, ::mlir::Value value,
      ::llvm::function_ref<::mlir::LogicalResult(UnitLowering &, ::mlir::Value)>
          update);
  ::mlir::FailureOr<::mlir::Value> lowerSinglePropagationDelay(bool netDelay);
  ::mlir::LogicalResult
  emitCycleDelaySuspend(semantic::SVCycleDelayControlOp control,
                        ::mlir::Block *continuation,
                        ::mlir::ValueRange continuationOperands = {});
  ::mlir::LogicalResult
  lowerClockingEventMonitor(::mlir::ArrayRef<::mlir::Operation *> roots);
  ::mlir::FailureOr<::mlir::Value> lowerDelayValue(::mlir::Operation *control);
  ::mlir::FailureOr<::mlir::Value>
  lowerDelayExpression(::mlir::Operation *expression,
                       ::mlir::Location location, bool propagation = false);
  ::mlir::FailureOr<std::array<::mlir::Value, 3>>
  lowerRuntimePropagationDelays(unsigned limit = 3, bool netDelay = true);
  ::mlir::LogicalResult lowerWait(semantic::SVWaitStatementOp op);
  ::mlir::LogicalResult
  lowerEventTrigger(semantic::SVEventTriggerStatementOp op);
  /// Share the indices evaluated at @ between the initial read and the
  /// observer binding of one event primary (IEEE 1800-2023 14.15).
  struct ClockingIndices {
    UnitLowering &unit;
    ::mlir::SmallVector<::mlir::Operation *> captured;
    ::mlir::LogicalResult capture(::mlir::Operation *expression);
    ~ClockingIndices();
  };
  /// Whether the observer of `expression` tells that its value differs from a
  /// given one, instead of its value.
  static bool observesDifference(::mlir::Operation *expression);
  /// Evaluates the arguments of a monitor once and compares them with the
  /// values in its last line (IEEE 1800-2023 21.2.3). Goes on where they are to
  /// be displayed, with these values as expressionCaptures. Returns the block
  /// in which the monitor waits, or null if no argument can change.
  ::mlir::FailureOr<::mlir::Block *>
  lowerMonitorComparison(::mlir::ArrayRef<::mlir::Operation *> arguments);
  /// Binds the observers of that wait.
  ::mlir::LogicalResult
  bindMonitorReads(::mlir::ArrayRef<::mlir::Operation *> arguments,
                   ::mlir::Location location);
  /// The arguments that a monitor compares and displays as the text of %v.
  ::llvm::SmallPtrSet<::mlir::Operation *, 2> strengthArguments;
  bool showsStrength(::mlir::Operation *expression) const {
    return strengthArguments.contains(expression);
  }
  ::mlir::FailureOr<::mlir::Value>
  lowerStrengthText(::mlir::Operation *expression);
  static bool observesFlips(::mlir::Operation *expression);
  /// Binds such an observer. It compares with a copy of `current`.
  ::mlir::FailureOr<::mlir::Value>
  bindDifferenceObserver(::mlir::Operation *expression, ::mlir::Value current,
                         ::mlir::ValueRange dynamicDependencies,
                         ::mlir::Location location);
  ::mlir::FailureOr<::mlir::Value>
  bindObserver(::mlir::Operation *expression,
               ::mlir::ValueRange dynamicDependencies = {},
               bool includeStaticDependencies = true,
               const ::llvm::StringMap<::mlir::Value> *overrides = nullptr,
               bool narrowStaticDependencies = false);
  /// Whether an addressable event expression also lowers to a handle the
  /// scheduler can watch. A net is viewed only through packed windows of its
  /// storage, so selecting an element of an unpacked array of nets has to be
  /// observed instead.
  bool hasWatchableSignalHandle(::mlir::Operation *expression);
  /// Whether a wait can test an `iff` condition by the bits of its storage.
  bool hasConditionHandle(::mlir::Operation *condition);
  /// Whether a packed select in `expression` is not known to lie inside the
  /// value it selects from.
  bool maySelectOutsideValue(::mlir::Operation *expression);
  void recordSensitivity(::mlir::Value value);
  /// The design storage `id` of the compiler, through the execution context.
  ::mlir::Value getContextStorage(uint64_t id, ::mlir::Type type);
  /// Records that the procedural assign with the release epoch `epoch` drives
  /// the variable that `node` names, or 0 for none that a release evaluates
  /// again (IEEE 1800-2023 10.6.1, 10.6.2).
  void setReleaseOwner(::mlir::Operation *node, int64_t epoch);
  /// Ends the force of the bits of `target`, the variable that `node` names,
  /// that its release evaluates again without a delay. They keep the forced
  /// value until then; the release of the whole variable restores the others.
  void releaseReevaluatedBits(::mlir::Value target, ::mlir::Operation *node);
  /// Has the assignments that drive the variable that `node` names evaluated
  /// again (IEEE 1800-2023 10.6.2).
  void advanceReleaseEpochs(::mlir::Operation *node);
  /// Whether the variables a called subroutine's body reads join the implicit
  /// sensitivity being collected; `task` names a task callee.
  bool calleeBodyReadsAreSensitive(bool task);
  /// The same for a constructor or randomize callback, which are methods.
  bool methodBodyReadsAreSensitive();
  /// Record the parts of `reference` that an implicitly sensitive process
  /// reads: offsets and widths in turn, or all of it without `windows`.
  void recordReadWindows(::mlir::Value reference,
                         ::mlir::DenseI64ArrayAttr windows);
  /// Records a read through a constant `net.extract` view of `net`.
  void recordNetViewSensitivity(::mlir::Value view, ::mlir::Value net);
  void recordImplicitEventActivationLocal(::mlir::Value reference);
  void bindVPILocal(::mlir::FlatSymbolRefAttr declaration,
                    ::mlir::Value reference, ::mlir::Location location);
  /// Whether `call` is made by an event control or wait condition, whose
  /// evaluations report the managed values they read: the callee's copy that
  /// reports its own reads is called instead (IEEE 1800-2023 9.4.2).
  static bool reportsCalleeReads(::mlir::Operation *call);
  /// Whether the observer expression `root` calls a subroutine that reports
  /// what it reads.
  static bool callsReportingSubroutine(::mlir::Operation *root);
  /// Whether `root` (or any subroutine it calls) reads the bit representation
  /// of a real value, such as through $realtobits, $shortrealtobits, or a DPI
  /// import (IEEE 1800-2023 6.12, 20.5).
  bool observesRealBits(::mlir::Operation *root) const;
  /// Whether any watched dependency carries a real/shortreal type.
  static bool watchesRealType(::mlir::ValueRange values);
  /// Whether any watched dependency selects non-real bits from an untagged
  /// union that shares storage with a real/shortreal member (6.12, 7.3).
  static bool watchesUnionRealBits(::mlir::ValueRange values);
  /// Before the waiting process evaluates `roots`, the expressions of the
  /// computed wait it makes next, starts the reports of the subroutines they
  /// call, which that wait watches.
  void beginCalleeReads(::mlir::ArrayRef<::mlir::Operation *> roots,
                        ::mlir::Location location);
  /// Adds to the managed `dependencies` of the computed wait expression
  /// `root` one that the values the subroutines it calls read can take, when
  /// it has none. An iff guard needs none: what it reads cannot wake the
  /// waiter.
  /// Calls `each` with the storage or net of `key`, an "interface\nmember"
  /// name, in every instance of the interface.
  void forEachVirtualInterfaceInstanceMember(
      ::mlir::Attribute key, ::mlir::Location location,
      ::llvm::function_ref<void(::mlir::Value)> each);
  /// Watches the interface members a called subroutine reads through a
  /// virtual interface handle in every instance for explicit controls.
  ::mlir::LogicalResult
  recordCalleeVirtualInterfaceReads(::mlir::Operation *call,
                                    ::mlir::Location location);
  /// Records what a called subroutine writes as the own writes of an
  /// always_comb or always_latch process, or only those of the given captures
  /// and members. A conditional method may not run.
  enum class CalleeKind { Function, Method, ConditionalMethod };
  void
  recordCalleeWrites(::mlir::Operation *call, CalleeKind kind,
                     ::mlir::Location location,
                     const ::llvm::DenseSet<::mlir::Attribute> *only = nullptr);
  /// Records what the pre_randomize and post_randomize methods write that a
  /// randomize() call may run.
  void recordRandomizeHookWrites(semantic::SVCallExpressionOp op);
  void reserveCalleeReads(::mlir::Operation *root,
                          ::mlir::SmallVectorImpl<::mlir::Value> &dependencies);
  /// Reports the managed watch `watch`, which the wait point does not see and
  /// cannot make again, where it is made: the process reports what it reads
  /// while it evaluates the wait's expressions, from after `after` or the
  /// start of `start`, and the wait watches that through a placeholder
  /// dependency (IEEE 1800-2023 9.4.2).
  void reportManagedWatchWhereMade(::mlir::Value watch, ::mlir::Block *start,
                                   ::mlir::Operation *after);
  /// Records a read of every source property of `object`'s class and its
  /// bases, which a method called on it may read.
  void recordObjectPropertyReads(::mlir::Value object,
                                 ::mlir::Location location);
  /// Rebuilds the managed path of a watch at the current insertion point, so
  /// it dominates a wait there and selects the object current at that point.
  /// A read that a short-circuit skipped yields a null, dormant handle.
  ::mlir::FailureOr<::mlir::Value>
  rematerializeManagedInput(::mlir::Value value);
  ::mlir::FailureOr<::mlir::Value> makeManagedInput(::mlir::Value value);
  /// A managed watch rebuilt by rematerializeManagedInput; any other
  /// dependency is returned unchanged.
  ::mlir::FailureOr<::mlir::Value>
  rematerializeManagedWatch(::mlir::Value dependency);
  /// Like rematerializeManagedWatch, for a wait that does not evaluate what it
  /// waits for: an element read on another path is selected again by the value
  /// that its index has now.
  ::mlir::FailureOr<::mlir::Value>
  rematerializeImplicitWatch(::mlir::Value dependency);
  bool selectsElementsAgain = false;
  ::llvm::DenseMap<::mlir::Value, ::mlir::Value> branchInputs;
  // Share loads along a managed path within one explicit event or wait.
  bool sharesSelections = false;
  ::llvm::DenseMap<::mlir::Value, ::mlir::Value> selectedValues;
  /// Lets what is selected again for one wait share the loads, so that a path
  /// of handles is followed once and not once for each of its watches.
  struct SharedSelections {
    explicit SharedSelections(UnitLowering &lowering)
        : shares(lowering.sharesSelections, true),
          values(lowering.selectedValues, decltype(selectedValues){}) {}
    ::llvm::SaveAndRestore<bool> shares;
    ::llvm::SaveAndRestore<decltype(selectedValues)> values;
  };
  /// Bind an observer for a wait on a change of any of `watched`.
  ::mlir::Value bindReads(::llvm::StringRef name,
                          ::llvm::ArrayRef<::mlir::Value> watched);
  /// Collect the storage of every instance that a virtual interface in
  /// `expression` can select.
  ::mlir::LogicalResult
  collectVirtualInterfaceReads(::mlir::Operation *expression,
                               ::mlir::Location location,
                               ::llvm::SetVector<::mlir::Value> &reads);
  /// Wait for a change of any of `dependencies` or of what the process has
  /// reported to read (reportManagedWatchWhereMade).
  void emitReportedReadsWait(::mlir::ValueRange dependencies,
                             ::mlir::Block *continuation,
                             ::llvm::ArrayRef<::mlir::Value> observers = {},
                             ::llvm::ArrayRef<::mlir::Value> initials = {});
  bool isReferenceFormal(::mlir::Value reference);
  void recordArgumentRead(::mlir::Value reference);
  // Constant subscripts are part of the static prefix (11.5.3), and so is what
  // a select names within the element. A direct select keeps its expression.
  // Function summaries carry integral offsets.
  struct ContainerElement {
    ::mlir::Value reference;
    ::mlir::Operation *select;
    int64_t key = 0;
    /// The provenance offset of the array within the variable.
    uint64_t offset = 0;
    /// The bits of the element that count. Without a width the element is no
    /// packed value of an integral index, and an evaluator compares it.
    uint64_t low = 0, width = 0;
  };
  ::llvm::SmallVector<ContainerElement, 0> containerElements;
  /// Records `op` as the longest static prefix of a select if it names an
  /// element of a queue, dynamic or associative array, or a part of one.
  bool recordContainerElement(::mlir::Operation *op);
  /// The number of bits of an element of `array` that an element watch can
  /// compare, or 0.
  static uint64_t getWatchedElementWidth(::mlir::Type array);
  /// Reads the element of `container` with an integral index or key.
  ::mlir::FailureOr<::mlir::Value> readElementAt(::mlir::Value container,
                                                 int64_t index,
                                                 ::mlir::Location location);
  ::mlir::FailureOr<std::pair<::mlir::Value, ::mlir::Value>>
  observeArgument(::mlir::Value reference, ::mlir::Location location,
                  const ContainerElement *element = nullptr,
                  bool toBits = false);
  ::mlir::LogicalResult
  emitMixedReadsWait(::llvm::ArrayRef<::mlir::Value> raw,
                     ::llvm::ArrayRef<::mlir::Value> converted,
                     ::mlir::Block *continuation, ::mlir::Location location,
                     ::llvm::SmallVectorImpl<::mlir::Value> &observers,
                     ::llvm::SmallVectorImpl<::mlir::Value> &initials);
  /// Whether `value` is available in the block being lowered.
  bool dominatesCurrent(::mlir::Value value);
  void recordManagedRead(::mlir::Value reference, ::mlir::Location location);
  void recordContainerSizeRead(::mlir::Value container,
                               ::mlir::Location location);
  /// Whether the state of a built-in object or the coverage that is read now
  /// is a dependency of a wait. A method call adds nothing to always_comb
  /// (9.2.2.2.1) or @* (9.4.2.2).
  bool observesBuiltinState();
  /// The design storage of a rand_mode() or constraint_mode() that the objects
  /// of a class share.
  ::mlir::Value staticRandomizationMode(uint64_t storage, ::mlir::Type type,
                                        ::mlir::Location location);
  /// Reads a mode through `reference`. A wait depends on it, as it decides what
  /// randomize() returns.
  ::mlir::Value loadRandomizationMode(::mlir::Value reference,
                                      ::mlir::Location location);
  /// Records a read of the functional coverage of the design.
  void recordCoverageRead(::mlir::Location location);
  /// Records what the function that `op` calls reads, for a process that waits
  /// for the reads of the functions it calls (9.2.2.2.1). `candidate` is one of
  /// the functions that a call through a virtual interface can reach.
  ::mlir::LogicalResult
  recordCalleeReads(::mlir::Operation *op, ::mlir::Location location,
                    sim::VirtualInterfaceCalleeAttr candidate = {});
  /// Records a capture that a called function reads, with the dynamic arrays
  /// it holds when the function may read into them.
  ::mlir::LogicalResult recordCalleeRead(::mlir::Value capture, bool containers,
                                         ::mlir::DenseI64ArrayAttr windows,
                                         ::mlir::Location location);
  /// Returns `value`, what `op` reads, after watching the dynamic arrays it
  /// holds when it is read whole and not only selected from.
  /// Whether reads are being gathered for the implicit sensitivity of
  /// always_comb, always_latch or always @*.
  bool observesImplicitSensitivity() const;
  /// Procedural inferred lists exclude reads through handles. Port and
  /// continuous assignment observers still evaluate those reads.
  bool infersProceduralSensitivity();
  /// Watches the triggers of the events that the operand of `.triggered`
  /// names for an inferred list: those of the whole variable for @*, those of
  /// its longest static prefix for always_comb, and none behind a class handle
  /// or a virtual interface (9.2.2.2.1, 9.4.2.2, 25.9). `event` is what the
  /// operand selects now, if it is evaluated.
  ::mlir::LogicalResult recordNamedEvents(::mlir::Operation *operand,
                                          ::mlir::Value event);
  /// Watches the triggers of the events in `storage`, or of those in the parts
  /// `windows` of it.
  void recordEventTriggers(::mlir::Value storage, ::mlir::Location location,
                           ::mlir::DenseI64ArrayAttr windows = {},
                           uint64_t offset = 0);
  /// Watches the triggers of all events in `value`. How many it holds is known
  /// only at the wait if it has a dynamic array: then `value` itself is the
  /// dependency.
  void recordHeldEvents(::mlir::Value value, ::mlir::Location location);
  /// Reports each event in `value` to the wait that follows.
  ::mlir::LogicalResult reportHeldEvents(::mlir::Value value,
                                         ::mlir::Location location);
  /// Selects each of `holders`, dependencies of recordHeldEvents, again and
  /// reports its events. `reporting` says that the process has started to
  /// report what it reads.
  ::mlir::LogicalResult
  reportEventsAtWait(::llvm::ArrayRef<::mlir::Value> holders, bool reporting);
  /// Records the read of `variable`, which `name` names, through `select`
  /// without evaluating anything: its longest static prefix for always_comb.
  ::mlir::LogicalResult recordNamedRead(::mlir::Operation *select,
                                        ::mlir::Operation *name,
                                        ::mlir::Value variable);
  /// Watches the dynamic arrays in the longest static prefix of `op`, which
  /// change in place (9.2.2.2.1, 11.5.3). Returns false if `op` starts at no
  /// variable that the process captures. A select that was lowered already
  /// watches the array that it indexes itself: `lowered` leaves that out.
  ::mlir::FailureOr<bool> recordPrefixContainers(::mlir::Operation *op,
                                                 bool lowered = false);
  /// Record names without evaluating an untaken branch or a size query.
  ::mlir::LogicalResult recordUnevaluatedReads(::mlir::Operation *root);
  /// Whether sensitivity is being gathered for the implicit event expression
  /// of `@*` (IEEE 1800-2023 9.4.2.2), as distinct from `always_comb` and
  /// `always_latch` (9.2.2.2.1) or an explicit event or wait expression.
  bool observesImplicitEvent() const;
  /// Whether `@*` waits for what is lowered now: anything but what appears only
  /// as the target of an assignment (IEEE 1800-2023 9.4.2.2). A subroutine call
  /// that writes a variable is no assignment.
  bool implicitEventReadsTarget() const;
  /// Records a reference that a subroutine call writes (for example a scope
  /// randomize() target) for `@*` sensitivity (IEEE 1800-2023 9.4.2.2).
  ::mlir::LogicalResult
  recordImplicitEventCallTarget(::mlir::Value reference,
                                ::mlir::Location location);
  /// Whether two values a wait watches are equal. Operations made again at
  /// the wait, in `block` after `start` (from its beginning when null), run
  /// one after another with no store between them, so equal ones compute
  /// equal values; any other operation that reads memory equals only itself.
  static bool computesSameValue(::mlir::Value left, ::mlir::Value right,
                                ::mlir::Block *block, ::mlir::Operation *start);
  /// Whether `reference` is what a virtual interface selected: the member of
  /// one of several instances (IEEE 1800-2023 25.9).
  bool isVirtualInterfaceSelection(::mlir::Value reference);
  /// What a dynamic array was loaded from, through the aggregates and dynamic
  /// arrays that hold it: the reference of a variable or an interface member,
  /// or a value that is neither, such as one read from an object.
  ::mlir::Value getHoldingReference(::mlir::Value container);
  ::mlir::FailureOr<::mlir::Value>
  watchWholeContainerRead(::mlir::Operation *op,
                          ::mlir::FailureOr<::mlir::Value> value, bool lvalue);
  /// Watches each dynamic array held where `reference` points, whose
  /// elements are read. `reader` says what reads them, in the refusal when
  /// they cannot all be watched. `windows`, when set, are the offsets and
  /// widths of the parts read.
  ::mlir::LogicalResult
  recordContainerContentsRead(::mlir::Value reference, ::llvm::StringRef reader,
                              ::mlir::Location location,
                              ::mlir::DenseI64ArrayAttr windows = {});
  /// Watches the dynamic arrays in a value read through a ref argument,
  /// whose elements change in place.
  ::mlir::LogicalResult recordHeldContainersRead(::mlir::Value value,
                                                 ::mlir::Location location);

  ::mlir::FailureOr<::mlir::Value>
  convert(::mlir::Value value, ::mlir::Type targetType, bool sourceSigned,
          ::mlir::Location location, bool targetSigned = false);
  /// Lowers the index of an associative-array lookup to the array's key. A
  /// four-state index of an integral key stays four-state and keeps every X
  /// or Z bit, so that the lookup is invalid (IEEE 1800-2023 7.8.4).
  ::mlir::FailureOr<::mlir::Value> lowerAssocKey(::mlir::Operation *node,
                                                 sim::AssocArrayType array,
                                                 ::mlir::Location location);
  ::mlir::FailureOr<::mlir::Value> convertContainerBitstream(
      ::mlir::Value value, ::mlir::Type targetType, ::mlir::Type targetScalar,
      ::mlir::Type sourceElement, ::mlir::Location location);
  /// The value of type `bits` (getComparedBitsType) that a monitor compares for
  /// the unpacked array or structure `value`.
  ::mlir::FailureOr<::mlir::Value> lowerComparedBits(::mlir::Value value,
                                                     ::mlir::Type bits,
                                                     ::mlir::Location location);
  ::mlir::FailureOr<::mlir::Value>
  convertFixedAggregateBitstream(::mlir::Value value, ::mlir::Type targetType,
                                 ::mlir::Type targetScalar,
                                 ::mlir::Location location);
  ::mlir::FailureOr<::mlir::Value> convertRecursiveBitstream(
      ::mlir::Value value, ::mlir::Type targetType, ::mlir::Type targetScalar,
      ::mlir::Location location, bool allowHiddenRoot = false);
  ::mlir::FailureOr<::mlir::Value>
  convertStringBitstream(::mlir::Value value, ::mlir::Type targetType,
                         ::mlir::Type targetScalar, ::mlir::Location location);
  ::mlir::FailureOr<::mlir::Value> convertExplicitBitstreamToPacked(
      ::mlir::Value value, ::mlir::Type targetScalar, ::mlir::Location location,
      bool allowHiddenRoot = false);
  ::mlir::FailureOr<::mlir::Value> convertFixedBitstreamTarget(
      ::mlir::Value value, ::mlir::Type targetType, ::mlir::Location location,
      bool allowHiddenRoot = false, bool dpiLayout = false);
  /// Rounds an f64 toward zero, keeping NaN and infinities, with operations
  /// both execution tiers share.
  ::mlir::Value truncateReal(::mlir::Value real, ::mlir::Location location);
  /// The two-state bits of a packed scalar and whether it has no X or Z bit;
  /// a two-state scalar is returned unchanged and is always known.
  std::pair<::mlir::Value, ::mlir::Value>
  splitKnownBits(::mlir::Value scalar, ::mlir::Location location);
  ::mlir::FailureOr<::mlir::Value> toPackedScalar(::mlir::Value value,
                                                  ::mlir::Location location);
  /// Compare a floating-point selector against one `case` label or `inside`
  /// set member. IEEE 1800-2017 11.3.1 makes the comparison real whenever
  /// either operand is, so both sides widen to the larger float type first.
  /// `integerPredicate` names the ordering the caller wants; anything other
  /// than an upper or lower bound compares for equality.
  ::mlir::FailureOr<::mlir::Value> compareFloatMember(
      ::mlir::Value selector, ::mlir::Value candidate, bool signedCandidate,
      ::mlir::arith::CmpIPredicate integerPredicate, ::mlir::Location location);
  /// The value of a `case` label or `inside` set member that is the literal
  /// null, which has the type of the selector, or a null value for others.
  ::mlir::Value createNullMember(::mlir::Operation *member,
                                 ::mlir::Type selectorType);
  /// Convert an integral queue / dynamic-array index to the signed runtime
  /// representation without conflating an X/Z-containing four-state index
  /// with integer zero.  The container runtime already defines every negative
  /// index as invalid, so -1 is the common sentinel for an unknown index.
  ::mlir::FailureOr<::mlir::Value> toContainerIndex(::mlir::Value value,
                                                    bool sourceSigned,
                                                    ::mlir::Location location,
                                                    bool saturate = true);
  /// Convert an index that is an integer argument: a queue method's `input
  /// integer` index (7.10.2.2, 7.10.2.3) or a string character's int index
  /// (6.16.2, 6.16.3). The actual becomes a 32-bit integer as it is passed
  /// (10.8); x or z bits in those 32 bits make the index invalid.
  ::mlir::FailureOr<::mlir::Value>
  toIntegerArgumentIndex(::mlir::Value value, ::mlir::Operation *actual,
                         ::mlir::Location location);
  /// Convert the two-state bits of an index to i64, saturating a wider value
  /// so that one past the int64 range stays out of range.
  ::mlir::FailureOr<::mlir::Value> convertIndexToI64(::mlir::Value bits,
                                                     bool sourceSigned,
                                                     ::mlir::Location location);
  /// Widen a fixed-array index to the form the dynamic array operations take:
  /// one bit wider than both the source index and the i64 the declared bounds
  /// are compared in, so a source-range index can neither wrap nor lose its
  /// sign. Four-state indices keep their unknown plane, which IEEE 1800-2023
  /// 7.4.5 makes an invalid index.
  ::mlir::FailureOr<::mlir::Value> toArrayIndex(::mlir::Value value,
                                                bool sourceSigned,
                                                ::mlir::Location location);
  ::mlir::FailureOr<::mlir::Value>
  formatTaggedUnionPattern(::mlir::Value value, ::mlir::Type semanticType,
                           ::mlir::ArrayAttr enumFormats,
                           ::mlir::Location location);
  // Render a value as the assignment pattern IEEE 1800-2023 21.2.1.6 gives
  // %p. Its source type `semanticType`, when known, names packed-structure
  // fields and, with `enumFormats`, enum elements. The shape is static, so
  // the pattern punctuation becomes a format string and the singular
  // elements become its arguments; a container whose elements need source
  // names is rendered element by element.
  ::mlir::FailureOr<::mlir::Value>
  formatAssignmentPattern(::mlir::Value value, ::mlir::Type semanticType,
                          ::mlir::ArrayAttr enumFormats,
                          ::mlir::Location location);
  ::mlir::FailureOr<::mlir::Value>
  formatContainerPattern(::mlir::Value container, ::mlir::Type semanticType,
                         ::mlir::ArrayAttr enumFormats,
                         ::mlir::Location location);
  ::mlir::FailureOr<std::pair<::mlir::Value, ::mlir::Value>>
  formatUnpackedAggregateRaw(::mlir::Value value, ::mlir::Location location,
                             char mode);
  ::mlir::IntegerAttr designTimePrecisionExponent();
  // One design-precision tick in femtoseconds, the unit every lowered
  // simulation delay is counted in.
  ::mlir::FailureOr<uint64_t>
  designTimePrecisionFemtoseconds(::mlir::Location location);
  // Map an assignment-pattern index key onto the element ordinal the aggregate
  // stores it at. IEEE 1800-2017 10.9.1 writes the key in the array's own
  // declared index range, which may descend and may start below zero.
  ::mlir::FailureOr<int64_t> declaredIndexOrdinal(::mlir::Type aggregate,
                                                  ::mlir::Operation *key);
  // The current simulation time expressed in the code unit's time units, the
  // scale IEEE 1800-2017 20.3.1 gives $time and 21.2.1.5 gives %t.
  ::mlir::FailureOr<::mlir::Value>
  currentTimeInUnits(::mlir::Location location);
  // Emit the IEEE 1800-2017 20.2 Table 20-1 diagnostic for a $finish or $stop
  // whose verbosity is not the constant 0.
  ::mlir::LogicalResult emitTerminationDiagnostic(::mlir::StringRef name,
                                                  ::mlir::Value verbosity,
                                                  ::mlir::Location location);
  ::mlir::FailureOr<::mlir::Value> truthValue(::mlir::Value value,
                                              ::mlir::Location location);
  ::mlir::FailureOr<::mlir::Value> toLogic(::mlir::Value value,
                                           ::mlir::Location location);
  ::mlir::FailureOr<::mlir::Value>
  captureCoverageAggregate(::mlir::Value value, ::mlir::Location location);
  /// A dynamic array whose one element is a copy of the value.
  ::mlir::FailureOr<::mlir::Value> boxValue(::mlir::Value value,
                                            ::mlir::Location location);
  /// Whether the queues, dynamic arrays and associative arrays in `value` are
  /// held by `holders` uses of it and nothing else: each was created or cloned
  /// here and since only filled (a container or associative-array write copies
  /// the element it stores), and an aggregate holds each such operand once.
  static bool holdsOwnSequentialContainers(::mlir::Value value,
                                           unsigned holders);
  ::mlir::Value copyInitialValue(::mlir::Value value,
                                 ::mlir::Location location);
  ::mlir::Value cloneSequentialValue(::mlir::Value value,
                                     ::mlir::Location location);
  ::mlir::FailureOr<::mlir::Value>
  ensureSequentialContainer(::mlir::Value value, ::mlir::Location location);
  ::mlir::FailureOr<::mlir::Value> createAssocArray(sim::AssocArrayType type,
                                                    ::mlir::Location location);
  ::mlir::FailureOr<::mlir::Value> ensureAssocArray(::mlir::Value value,
                                                    ::mlir::Location location);
  ::mlir::FailureOr<std::pair<::mlir::Value, ::mlir::Value>>
  traverseAssoc(::mlir::Value array, ::mlir::Value key, int32_t direction,
                bool endpoint, ::mlir::Location location);
  ::mlir::Type getReferenceElementType(::mlir::Value reference) const;
  /// Whether selections of \p base address storage this unit only borrows
  /// through a coverage snapshot or a managed, formal or escaping reference.
  bool isBorrowedAggregate(::mlir::Operation *base);
  /// Whether `base` selects within an element of a queue, dynamic array or
  /// associative array.
  bool selectsContainerElement(::mlir::Operation *base);
  ::mlir::FailureOr<::mlir::Value> loadReference(::mlir::Value reference,
                                                 ::mlir::Location location);
  /// One select between a variable and the value read from it.
  struct ReadSelect {
    /// The index of an array element, or null for a member.
    ::mlir::Value index;
    unsigned ordinal = 0;
    ::mlir::Type input;
    ::mlir::Type result;
    /// The dynamic array or queue indexed by `index`, or null for a fixed
    /// array.
    ::mlir::Value container;
  };
  /// The selects through which `reference` names its storage, starting at the
  /// one nearest to the variable.
  ::llvm::SmallVector<ReadSelect> getReadSelects(::mlir::Value reference) const;
  /// The field of `owner` where `slot` is, whose class handles have type
  /// `storageType`.
  ::mlir::Value randomObjectReference(::mlir::Value owner,
                                      const RandomObjectSlot &slot,
                                      ::mlir::Type storageType,
                                      ::mlir::Location location);
  /// The class handle in `slot`, given the field that randomObjectReference
  /// names or the object that owns it.
  ::mlir::FailureOr<::mlir::Value>
  loadRandomObject(::mlir::Value reference, const RandomObjectSlot &slot,
                   ::mlir::Location location);
  ::mlir::FailureOr<::mlir::Value>
  loadRandomObject(::mlir::Value owner, const RandomObjectSlot &slot,
                   ::mlir::Type storageType, ::mlir::Location location);
  /// Reads the storage `reference` names.
  ::mlir::FailureOr<::mlir::Value> loadStorage(::mlir::Value reference,
                                               ::mlir::Location location);
  /// `loaded`, the value read through `reference`, or, where an array index on
  /// the way names no element, what IEEE 1800-2023 Table 7-1 gives instead.
  ::mlir::Value readElementOrDefault(::mlir::Value reference,
                                     ::mlir::Value loaded,
                                     ::mlir::Location location);
  /// `exists ? stored : missing`, remembered as a read of one element.
  ::mlir::Value chooseStoredElement(::mlir::Value exists, ::mlir::Value stored,
                                    ::mlir::Value missing,
                                    ::mlir::Location location);
  /// A choice that chooseStoredContainers made last.
  struct ContainerChoice {
    ::mlir::Value merged;
    ::mlir::Block *origin;
    ::llvm::SmallVector<::mlir::Block *> blocks;
    ::mlir::Value stored;
    std::function<::mlir::Value()> denotesElement;
    bool testsContainer;
    ::mlir::Type type;
    ::llvm::SmallVector<ReadSelect> selects;
  };
  /// `denotesElement() ? stored : missing`, where `missing` is the part
  /// `selects` read of an element of `type` with containers that have declared
  /// defaults. Makes it only where the element does not exist. With
  /// `testsContainer`, a container in `stored` proves that the element exists,
  /// so that a read of one tests nothing more.
  ::mlir::Value chooseStoredContainers(
      ::mlir::Value stored, std::function<::mlir::Value()> denotesElement,
      bool testsContainer, ::mlir::Type type,
      ::llvm::ArrayRef<ReadSelect> selects, ::mlir::Location location);
  /// Removes the code of the choice that made `merged`, when nothing follows
  /// it yet, so that a part of the element is read and chosen alone.
  std::optional<ContainerChoice> takeBackContainerChoice(::mlir::Value merged);
  /// Reads the member `select` of the element of such a choice.
  ::mlir::Value readChosenMember(ContainerChoice &choice,
                                 const ReadSelect &select,
                                 ::mlir::Location location);
  /// The choice, when chooseStoredElement made `value`.
  ::mlir::arith::SelectOp getStoredElementChoice(::mlir::Value value) const;
  /// The element read from storage, when chooseStoredElement made `value`. An
  /// element that does not exist holds nothing to watch.
  ::mlir::Value getStoredElement(::mlir::Value value) const;
  /// The part `selects` read of an array element of `type` that does not exist.
  /// Makes no other part of the element.
  ::mlir::Value createMissingPart(::mlir::Type type,
                                  ::llvm::ArrayRef<ReadSelect> selects,
                                  ::mlir::Location location);
  /// The part `select` reads of `missing`, the value of an array element that
  /// does not exist.
  ::mlir::Value readMissingPart(::mlir::Value missing, const ReadSelect &select,
                                ::mlir::Location location);
  /// The member or constant element `ordinal` of `aggregate`.
  ::mlir::Value readMember(::mlir::Value aggregate, unsigned ordinal,
                           ::mlir::Type memberType, ::mlir::Location location);
  /// `array[index]` of a fixed array value.
  ::mlir::Value readArrayElement(::mlir::Value array, ::mlir::Value index,
                                 ::mlir::Type elementType,
                                 ::mlir::Location location);
  /// `container[index]` of a dynamic array or queue.
  ::mlir::Value readContainerElement(::mlir::Value container,
                                     ::mlir::Value index,
                                     ::mlir::Type elementType,
                                     ::mlir::Location location);
  /// Records that `container` was read or made where `source` was read.
  void recordContainerSource(::mlir::Value container, ::mlir::Value source);
  /// Stores the empty container made for a variable that holds none, so that
  /// a reference to one of its elements has an owner.
  ::mlir::LogicalResult publishContainer(::mlir::Value reference,
                                         ::mlir::Value container,
                                         ::mlir::Location location);
  /// `part` is as in simulation.argument_ref.store.
  ::mlir::LogicalResult
  storeReference(::mlir::Value reference, ::mlir::Value value,
                 ::mlir::Location location,
                 StoredValue stored = StoredValue::Borrowed,
                 ::mlir::DenseI64ArrayAttr part = {});
  ::mlir::FailureOr<::mlir::Value>
  toArgumentReference(::mlir::Value reference, ::mlir::Type elementType,
                      ::mlir::Location location);
  /// Convert the actual of a ref formal, which the subroutine may read.
  ::mlir::FailureOr<::mlir::Value>
  bindReferenceArgument(::mlir::Value actual, ::mlir::Type formalType,
                        ::mlir::Location location, bool reportingCall = false);
  /// Loads the array that a reference to one of its elements selects in.
  /// Creates the associative array entry that holds it where there is none.
  /// When `invalidKey` is provided and the associative key can hold X or Z
  /// bits, it receives an i1 that is true when the key is unknown and no entry
  /// exists (IEEE 1800-2023 7.8.6, 7.8.7, 7.9.11).
  ::mlir::FailureOr<::mlir::Value>
  loadOwningContainer(::mlir::Value reference, ::mlir::Location location,
                      ::mlir::Value *invalidKey = nullptr);
  /// Allocates the nonexistent associative array entry that the actual of a
  /// ref formal names or selects from (IEEE 1800-2023 7.8.7). When
  /// `invalidKey` is provided and the associative key can hold X or Z bits, it
  /// receives an i1 that is true when the key is unknown and no entry exists.
  ::mlir::LogicalResult allocateReferencedEntry(
      ::mlir::Value actual, ::mlir::Location location,
      bool *allocated = nullptr, ::mlir::Value *invalidKey = nullptr);
  ::mlir::LogicalResult
  emitFunctionReturn(::mlir::Location location,
                     std::optional<::mlir::Value> explicitResult,
                     bool resultSigned = false, bool emitBlockEventEnd = true);
  // Return from the current function when a preceding call requested
  // termination, and continue lowering on the path where it did not.
  ::mlir::LogicalResult emitTerminationPoll(::mlir::Location location);
  void emitCovergroupBlockEvent(uint64_t targetID, uint32_t eventKind,
                                ::mlir::Location location);
  ::mlir::Block *addBlock();
  void setCurrent(::mlir::Block *block);
  /// Continues in `block`, which each tick of an assertion clock enters.
  void beginSampledTick(::mlir::Block *block);
  /// The result of a sampled value function that has its history advanced at
  /// the start of the tick.
  ::mlir::FailureOr<::mlir::Value>
  lowerAtSampledTick(semantic::SVCallExpressionOp call);
  // Whether `block` runs inside an occurrence of the clocking event given by
  // `clock` and `edge`: nullopt when it does not, a null Value when every path
  // into it does, and a predicate when only some do. A plain event control on
  // the same signal and edge counts as the occurrence, per IEEE 1800-2017
  // 14.16, unless `clockingBlockOnly` demands the clocking block itself --
  // which an event qualified by an iff does, because the plain control proves
  // nothing about the condition.
  std::optional<::mlir::Value>
  getCurrentClockingOccurrence(::mlir::Block *block, ::mlir::Value clock,
                               sim::EdgeKind edge,
                               bool clockingBlockOnly = false) const;
  // Whether every path into `block` comes, without a suspension between, from
  // a plain event control on exactly `clock` and `edge` -- the clocking event
  // itself, not a clocking block's event (IEEE 1800-2023 14.10).
  bool isWokenByClockingEventOnly(::mlir::Block *block, ::mlir::Value clock,
                                  sim::EdgeKind edge) const;
  // The descriptors and width under which the runtime tracks a clock from time
  // zero (IEEE 1800-2023 14.10, 14.16): one bit for an edge, which only the
  // least significant bit has (9.4.2), and otherwise the packed width.
  struct TrackedClock {
    ::llvm::SmallVector<int64_t> descriptors;
    unsigned width;
  };
  // Those of `clock`, the clock of a static clocking event named by `path`, or
  // nullopt when the runtime cannot track it.
  std::optional<TrackedClock> getTrackedClock(::mlir::Value clock,
                                              sim::EdgeKind edge,
                                              ::mlir::StringAttr path) const;
  // Those of `clock`, the clock that `access` names through `interface`: it is
  // the clock member of whichever instance the handle selects, so each one is
  // tracked.
  std::optional<TrackedClock>
  getTrackedVirtualClock(::mlir::Value clock, sim::EdgeKind edge,
                         ::mlir::Operation *access,
                         sim::VirtualInterfaceType interface);
  /// Declare an observer of `captures` that the caller gives a body.
  sim::SimFuncOp
  outlineObserver(std::string identity, ::llvm::StringRef debugName,
                  ::mlir::TypeRange captures, ::mlir::Type resultType,
                  ObserverResult resultKind, ::mlir::Location location);
  ::mlir::FailureOr<::mlir::Value> bindHandlePrimary(::mlir::Value handle,
                                                     ::mlir::Type resultType,
                                                     ObserverResult resultKind,
                                                     ::mlir::Operation *source);
  ::mlir::FailureOr<::mlir::Value> bindEventPrimary(::mlir::Value event,
                                                    ::mlir::Operation *source);
  // The observer of `clock`, the clock or the monitor event of a clocking
  // block that the timing control `source` waits for, and its value now.
  ::mlir::FailureOr<std::pair<::mlir::Value, ::mlir::Value>>
  bindClockPrimary(::mlir::Value clock, ::mlir::Operation *source);
  // Wait for the clocking block event of the clocking event, `edge` of `clock`,
  // that has occurred in this time step. The block event is still to come in
  // the Observed region (IEEE 1800-2023 14.10); a process that is suspended
  // across it waits for the next one (9.7). `region` is ObservedEnd for a
  // process that resumes at the end of that region, and else null.
  ::mlir::LogicalResult emitPendingBlockEventWait(::mlir::Value clock,
                                                  sim::EdgeKind edge,
                                                  ::mlir::Operation *source,
                                                  sim::EventRegionAttr region,
                                                  ::mlir::Block *successor,
                                                  ::mlir::ValueRange operands);
  void emitBranch(::mlir::Block *destination);
  void emitControlLeaves(size_t first, ::mlir::Location location);
  bool hasVPIFrameInstrumentation() const;
  void registerVPIObservedRef(::mlir::Value reference);
  void enterVPIRootFrame();
  bool enterVPIStatementFrame(::mlir::Operation *statement);
  void emitVPIFrameLeaves(size_t first, ::mlir::Location location);
  ::mlir::SmallVector<::mlir::Value> getVPIObservedRefs(size_t first = 0) const;
  void emitVPICheckpoint(::mlir::Operation *statement);

  ::mlir::InFlightDiagnostic unsupported(::mlir::Operation *op);
  void recordImplicitWrite(::mlir::Value value, bool nonblocking = false);
  /// Records a write of one member, by its ordinal, of what `reference`
  /// names; false when its window is not known.
  bool recordImplicitMemberWrite(::mlir::Value reference, unsigned ordinal,
                                 bool nonblocking);
  /// Records the static prefix of a write through a computed index or
  /// through a member of an untagged union.
  bool recordPartWrite(const CapturedLValue &target, bool nonblocking);
  /// Records a variable, or a part of it, that holds a dynamic array and that
  /// the process replaces whole or changes with a built-in method.
  ::mlir::Value containerEpoch(::mlir::Value reference, ::mlir::Value container,
                                 ::mlir::Location location);
  /// The owning storage, class-field, or argument reference at the root of
  /// `lvalue`, or null when none can be notified by `container.notify_owner`.
  static ::mlir::Value containerOwnerReference(const CapturedLValue &lvalue);
  void recordWholeContainerWrite(::mlir::Value reference, bool nonblocking);
  /// Record that a called function writes a part of `value` not known here.
  void recordCalleePartWrite(::mlir::Value value, bool nonblocking);
  /// Record a read of what `reference` names, for a subroutine that reads it.
  ::mlir::LogicalResult recordReferenceRead(::mlir::Value reference,
                                            ::mlir::Location location,
                                            bool reportingCall = false);
  /// A view of bits [offset, offset + width) of a packed declaration whose
  /// packed scalar type is `scalar`, created at the current insertion point.
  ::mlir::Value createReadWindowView(::mlir::Value reference,
                                     ::mlir::Type scalar, uint64_t offset,
                                     uint64_t width);
  void ensureVirtualInterfaceInventory();
  ::mlir::FailureOr<::mlir::Value>
  lowerVirtualInterfaceSignal(::mlir::Value interface, ::mlir::StringRef member,
                              ::mlir::Location location,
                              std::optional<uint64_t> scopeID = {});
  ::mlir::FailureOr<::mlir::Value> bindVirtualClockingObserver(
      ::mlir::Operation *expression,
      semantic::SVMemberAccessExpressionOp access, ::mlir::Value interface,
      ::mlir::Value selectedClock = {}, std::optional<uint64_t> scopeID = {});

  static bool isSignedNode(::mlir::Operation *op) {
    if (auto isSigned = op->getAttrOfType<::mlir::BoolAttr>("is_signed"))
      return isSigned.getValue();
    auto type = op->getAttrOfType<::mlir::TypeAttr>("semantic_type");
    return type && isSignedSemanticType(type.getValue());
  }

  sim::SimFuncOp function;
  const UnitLoweringInputs &loweringInputs;
  sim::SimDesignOp designOp;
  const UnitLoweringInputs::Design &snapshot;
  sim::SimCodeUnitDeclOp outlinedDeclaration;
  ::mlir::SymbolTableCollection localSymbols;
  ::mlir::OpBuilder builder;
  ::mlir::Block *current;
  /// SSA remapping for the short prepared initializer fragment encountered
  /// between semantic constructor statements.
  ::mlir::IRMapping preparedInitializerMapping;
  /// Values captured before an outlined callback replaces the corresponding
  /// cloned expression. This is used when an expression's source-region value
  /// must not be recomputed in the callback's later scheduling region.
  ::llvm::DenseMap<::mlir::Operation *, ::mlir::Value> expressionCaptures;
  /// The inputs in expressionCaptures belong to this one deferred report.
  bool deferredReport = false;
  /// How to evaluate a with clause for one element, once its iterator is bound,
  /// where the ordinary lowering would not do: a constraint keeps an evaluation
  /// error as a value.
  ::llvm::DenseMap<::mlir::Operation *,
                   ::llvm::function_ref<::mlir::FailureOr<::mlir::Value>()>>
      clauseEvaluators;
  ::mlir::FailureOr<::mlir::Value> lowerWithClause(::mlir::Operation *clause) {
    auto evaluator = clauseEvaluators.lookup(clause);
    return evaluator ? evaluator() : lowerExpression(clause);
  }
  // A DPI output may need the selected array's dimensions before an import.
  // Ordinary lvalue evaluation and its side effects belong to copy-out.
  // An inout actual is read on entry, where its calls and assignments run once.
  bool projectingActual = false;
  ::mlir::ArrayRef<ActualSelector> actualSelectors;
  /// The procedural assertion queue epoch of this process (IEEE 1800-2023
  /// 16.14.6); pending instances queued under an older epoch do not mature.
  ::mlir::Value proceduralAssertionEpoch;
  /// Storage of this process's deferred assertion epoch (IEEE 1800-2023
  /// 16.4.2), and the report enqueues it guards.
  ::std::optional<uint64_t> deferredAssertionEpoch;
  ::llvm::SmallVector<::mlir::Operation *> deferredEpochEnqueues;
  ::mlir::Value loadDeferredAssertionEpoch(::mlir::OpBuilder &builder,
                                           ::mlir::Location location,
                                           ::mlir::Value context,
                                           uint64_t storage);
  /// Whether this function is the procedure that owns its deferred report
  /// epoch: a fork branch or subroutine has other flush points.
  bool ownsDeferredAssertionEpoch() {
    switch (function.getEntryKind()) {
    case sim::EntryKind::Initial:
    case sim::EntryKind::Final:
    case sim::EntryKind::Always:
    case sim::EntryKind::AlwaysComb:
    case sim::EntryKind::AlwaysFF:
    case sim::EntryKind::AlwaysLatch:
      return true;
    default:
      return false;
    }
  }
  /// Mark a report pending on the epoch (its low bit) and return the value
  /// the report captures.
  ::mlir::Value armDeferredAssertionEpoch(::mlir::OpBuilder &builder,
                                          ::mlir::Location location,
                                          ::mlir::Value context,
                                          uint64_t storage);
  /// The expression whose lvalue a wait uses as its handle, and only reads.
  ::mlir::Operation *watchedSelection = nullptr;
  /// A wait statement that tests its condition itself (IEEE 1800-2023 9.4.3).
  /// The process has resumed only when a test after `suspension` succeeds.
  struct ConditionTest {
    ::mlir::Operation *suspension;
    /// The branch on the condition, to the statement or to `suspension`.
    ::mlir::Operation *decision;
    /// Whether the end of the wait flushes the queue of the process.
    bool flushesQueue;
  };
  ::llvm::SmallVector<ConditionTest, 2> conditionTests;
  /// Suspensions whose resumption is no procedural assertion flush point,
  /// although they wait on an event: an expect statement's completion.
  ::llvm::SmallPtrSet<::mlir::Operation *, 2> nonFlushingSuspensions;
  /// The label path of each procedural concurrent assertion in this unit whose
  /// label a disable names. Disabling a label clears only that assertion's
  /// pending instances (IEEE 1800-2023 16.14.6.4).
  ::llvm::DenseMap<::mlir::Operation *, ::llvm::StringRef>
      proceduralAssertionLabels;
  /// The exit of this process's outermost named block, and the local
  /// disable branches that reach it. Each is a procedural assertion flush
  /// point (IEEE 1800-2023 16.14.6.4). Another process may disable the block
  /// only when it is an external control target.
  ::mlir::Block *outermostScopeExit = nullptr;
  ::llvm::SmallVector<::mlir::Operation *, 2> outermostScopeDisables;
  sim::SimControlEnterOp externallyDisabledOutermostEnter;
  /// The design storage that a disable of an assertion or of the outermost
  /// scope of its procedure advances (AssertionEpochStorage).
  ::mlir::Value getAssertionEpoch(::mlir::IntegerAttr storage,
                                  ::mlir::Location location);
  /// Current-endpoint values paired with cloned global-future calls. The
  /// detached resolver compares these values with the next global tick.
  ::llvm::DenseMap<::mlir::Operation *, ::mlir::Value>
      globalFutureCurrentCaptures;
  /// Lvalue roots replaced while applying a clocking-output selection to its
  /// real source storage or persistent net driver.
  ::llvm::DenseMap<::mlir::Operation *, ::mlir::Value> lvalueExpressionCaptures;
  /// The target of a synchronous drive is lowered. Only nonblocking updates
  /// use it, so a part-select of it may be wider than the value it selects from.
  bool loweringClockingTarget = false;
  ::llvm::StringMap<::mlir::Value> values;
  ::llvm::StringMap<::mlir::Value> lvalues;
  struct CoverageInputBinding {
    ::mlir::Operation *formal = nullptr;
    ::mlir::Block *block = nullptr;
  };
  // Input formals start as SSA snapshots. Only address-taken inputs need a
  // local copy; aliases share the canonical formal's copy in its binding block.
  ::llvm::StringMap<CoverageInputBinding> coverageInputs;
  /// Stable lexical cells used only when binding outlined observers. Ordinary
  /// expressions and fork branches retain their value-oriented bindings.
  ::llvm::StringMap<::mlir::Value> observerCaptureOverrides;
  /// The base an lvalue select was already captured from, which lowering the
  /// select uses instead of evaluating the base again.
  ::llvm::DenseMap<::mlir::Operation *, ::mlir::Value> capturedSelectionBases;
  ::llvm::StringMap<uint64_t> descriptorIDs;
  ::llvm::DenseMap<uint64_t, ::mlir::Value> nodeLvalues;
  bool deferDriverResolution = false;
  /// The bits of the value about to be written that its driver releases.
  ::mlir::Value highZMask;
  /// While the low bank is written: variables take their value with the high
  /// one.
  bool writesLowBank = false;
  /// The storages of the masks that this unit read, which it waits for.
  ::llvm::SetVector<std::pair<uint64_t, ::mlir::Type>> highZReads;
  uint64_t nextInertialDriveComponent = 0;
  // While lowering an output of a VPI-writable gate without delays: the mark
  // of its plain driver writes, and their count.
  ::talos::sim::VPIDelaySiteAttr gateOutputSite;
  unsigned gateOutputDrives = 0;
  /// Returns the destination storage descriptor ID if `reference` writes to a
  /// procedural specify-path destination outside a declaration initializer.
  std::optional<uint64_t>
  getProceduralTimingPathStorageID(::mlir::Value reference) const;
  ::mlir::LogicalResult
  lowerSystemTimingCheck(::mlir::ArrayRef<::mlir::Operation *> roots);
  /// Loads the unit's mutable delay cells from captured i64 tick storage.
  ::mlir::FailureOr<::llvm::SmallVector<::mlir::Value, 3>>
  loadDelayCells(::mlir::DenseI64ArrayAttr cells, ::mlir::Location location);
  /// Loads the current rise, fall and turn-off scheduler delays.
  ::mlir::FailureOr<std::array<::mlir::Value, 3>>
  loadPropagationDelayCells(::mlir::DenseI64ArrayAttr cells,
                            ::mlir::Location location);
  ::llvm::StringMap<std::array<::mlir::Value, 2>> strengthDriverLvalues;
  ::llvm::DenseMap<uint64_t, std::array<::mlir::Value, 2>> strengthNodeLvalues;
  ::llvm::StringMap<::mlir::Value> localDefaults;
  ::llvm::StringSet<> automaticLocals;
  ::llvm::StringMap<::mlir::FlatSymbolRefAttr> vpiLocalDeclarations;
  ::llvm::StringMap<::mlir::Value> copyOutDestinations;
  ::llvm::StringMap<::mlir::Value> iteratorIndices;
  bool virtualInterfaceInventoryReady = false;
  using VirtualMemberTargets =
      ::mlir::SmallVector<std::pair<uint64_t, uint64_t>>;
  ::llvm::StringMap<VirtualMemberTargets> virtualInterfaceInstanceMembers;
  /// Interface identities with at least one elaborated instance.
  ::llvm::StringSet<> virtualInterfaceInstanceTypes;
  ::llvm::StringMap<VirtualMemberTargets> virtualInterfaceStorageMembers;
  ::llvm::StringMap<VirtualMemberTargets> virtualInterfaceNetMembers;
  ::llvm::StringMap<VirtualMemberTargets> virtualInterfaceEventMembers;
  ::llvm::StringMap<VirtualMemberTargets> virtualInterfaceDriverMembers;
  ::llvm::DenseMap<uint64_t, ::mlir::Value> virtualInterfaceStorageHandles;
  ::llvm::DenseMap<uint64_t, ::mlir::Value> virtualInterfaceNetHandles;
  ::llvm::DenseMap<uint64_t, ::mlir::Value> virtualInterfaceEventHandles;
  ::llvm::DenseMap<uint64_t, ::mlir::Value> virtualInterfaceDriverHandles;
  ::llvm::DenseMap<uint64_t, ::mlir::Type> virtualInterfaceStorageTypes;
  /// The variable and the selects of it that a port of an interface instance
  /// connects to, by an identity in place of a storage descriptor.
  ::llvm::DenseMap<uint64_t,
                   std::pair<uint64_t, ::llvm::SmallVector<int64_t, 2>>>
      virtualInterfacePortViews;
  ::llvm::DenseMap<uint64_t, ::mlir::Type> virtualInterfaceNetTypes;
  ::llvm::SetVector<::mlir::Value> virtualInterfaceReadSensitivity;
  ::llvm::SetVector<::mlir::Value> virtualInterfaceWrittenSensitivity;
  /// The reference a virtual interface member written through the handle
  /// selects, with the storage of each instance it can select.
  ::llvm::MapVector<::mlir::Value, ::llvm::SmallVector<::mlir::Value>>
      virtualInterfaceWrittenSelections;
  struct ClockingOccurrence {
    ::mlir::Value clock;
    /// Null means that every path into the block is clock-synchronized.
    ::mlir::Value predicate;
    /// The edge the block was reached on. For an occurrence a plain event
    /// control established, the edge decides whether the process is coincident
    /// with a clocking block's event. A clocking block's own event is another
    /// block's event on the same clock when this edge is one of its edges.
    sim::EdgeKind edge = sim::EdgeKind::Change;
    /// Whether @(clocking_block) or ## established the occurrence, rather than
    /// a plain event control that happens to name the same signal and edge.
    bool fromClockingBlock = true;
  };
  ::llvm::DenseMap<::mlir::Block *, ClockingOccurrence>
      clockingEventContinuations;
  ::llvm::DenseSet<::mlir::Block *> timingBoundaryContinuations;
  /// Blocks with paths into them that are not emitted yet: loop headers
  /// before their back edges and recursive randsequence production entries
  /// before all their calls. Lowering does not see every path into them.
  ::llvm::DenseSet<::mlir::Block *> openLoopHeaders;
  /// Mark `header` open until the returned guard is destroyed.
  [[nodiscard]] auto openLoopHeader(::mlir::Block *header) {
    openLoopHeaders.insert(header);
    return ::llvm::scope_exit(
        [this, header] { openLoopHeaders.erase(header); });
  }
  // Whether emitEventSuspend lowers a procedural event control, which may
  // become more than one wait, rather than an assertion's clock, whose single
  // wait the caller then gives the monitor's resume region.
  bool proceduralEventControl = false;
  // The occurrence that every path into `block` reaches, as
  // getCurrentClockingOccurrence reports it, among those `matches` accepts.
  std::optional<::mlir::Value> findClockingOccurrence(
      ::mlir::Block *block,
      ::llvm::function_ref<bool(const ClockingOccurrence &)> matches) const;
  bool coverageBlockEventStarted = false;
  ::llvm::DenseMap<::mlir::Operation *, semantic::SVCovergroupBodySymbolOp>
      covergroupOptionBodies;
  ::mlir::Value thisObject;
  // The object of the scope containing a randomize() with call, live
  // only while its inline constraints are lowered. IEEE 1800-2017 18.7
  // resolves a name that the randomize() with object class does not
  // declare in that scope instead, so both objects are addressable.
  ::mlir::Value enclosingThisObject;
  /// The random object inside `thisObject` that a constraint function call
  /// runs on, while that call is lowered.
  ::mlir::Operation *nestedObjectCall = nullptr;
  ::mlir::Value nestedObject;
  ::mlir::Value taskControlActivation;
  ::llvm::SetVector<::mlir::Value> sensitivity;
  /// A null container read is normalized to a temporary empty container by a
  /// merge block. Keep the pre-normalization handle so an implicit process can
  /// rebuild its mutation watch at the stable wait point instead of retaining
  /// a branch-local merge argument.
  ::llvm::DenseMap<::mlir::Value, ::mlir::Value> materializedContainerSources;
  ::llvm::DenseMap<::mlir::Value, ::mlir::Value> storedElements;
  std::optional<ContainerChoice> containerChoice;
  ::llvm::SetVector<::mlir::Value> *observedDependencies = nullptr;
  /// What the process being lowered reads for its implicit sensitivity.
  ::llvm::SetVector<::mlir::Value> *implicitProcessDependencySet = nullptr;
  /// References allocated while lowering the statement controlled by @*.
  /// They do not exist yet at that statement's pre-entry wait point.
  ::llvm::DenseSet<::mlir::Value> *implicitEventActivationLocals = nullptr;
  /// The dependencies of the statement controlled by @*, which are what the
  /// statement itself reads (IEEE 1800-2023 9.4.2.2).
  ::llvm::SetVector<::mlir::Value> *implicitEventDependencies = nullptr;
  /// Lowering code whose reads add no implicit sensitivity, such as the
  /// action blocks of an immediate assertion in always_comb (9.2.2.2.1).
  bool sensitivityExcluded = false;
  /// Set when `sensitivityExcluded` suppresses plain data reads (such as a
  /// discarded concatenation operand), so calls inside it still keep their own
  /// and their arguments' sensitivity (IEEE 1800-2023 9.2.2.2.1, 11.3.5).
  bool keepCallSensitivity = false;
  /// Constant select index currently being evaluated for observable effects, so
  /// `lowerExpression` lowers its body instead of folding it to a literal.
  ::mlir::Operation *evaluatingObservableIndex = nullptr;
  /// Lowering the action block of an immediate assertion, in a process or in a
  /// function that one may call.
  bool inAssertionAction = false;
  /// Marks the reads of sampled values and the calls that `lower` creates here
  /// if they add nothing to the implicit sensitivity.
  void markInsensitive(::mlir::Operation *operation) const;
  /// Only the receiver is excluded. Its indices remain inputs.
  bool excludingReceiver = false;
  /// The control in the source for each @* of an outlined copy.
  ::llvm::DenseMap<::mlir::Operation *, ::mlir::Operation *> outlinedControls;
  /// Provenance bit windows [offset, offset + width) accessed through a
  /// declaration-level reference; a whole or dynamic access records the full
  /// span as width UINT64_MAX. always_comb and always_latch compare the bits
  /// they read and write by longest static prefix (IEEE 1800-2023 9.2.2.2.1,
  /// 11.5.3).
  using ReferenceWindows =
      ::llvm::SmallVector<std::pair<uint64_t, uint64_t>, 1>;
  ::llvm::MapVector<::mlir::Value, ReferenceWindows> *observedWrites = nullptr;
  /// The variables among them that a nonblocking assignment writes.
  ::llvm::DenseSet<::mlir::Value> observedNonblockingWrites;
  /// The variables of which the process passes a part by ref.
  ::llvm::DenseSet<::mlir::Value> referenceActuals;
  /// The actual being lowered for a ref formal. Passing it is no write by the
  /// process: the subroutine reads it, and what it writes through the
  /// reference is its own (IEEE 1800-2023 13.5.2, 9.2.2.2.1).
  ::mlir::Operation *referenceActual = nullptr;
  /// Whether `operation` is `referenceActual` or the base it selects from.
  bool isReferenceActualBase(::mlir::Operation *operation) const;
  /// The variables of which a called function writes a part not known here,
  /// and whether it writes them with a nonblocking assignment.
  ::llvm::DenseMap<::mlir::Value, bool> calleePartWrites;
  /// The variables that a call through a virtual interface updates whole with
  /// a nonblocking assignment if the handle selects their instance.
  ::llvm::SetVector<::mlir::Value> selectedNonblockingWrites;
  /// A variable of an interface instance that the process names and that a
  /// virtual interface handle can select too has a reference for each: what is
  /// recorded in `writes` for one of them counts for the other.
  void shareInterfaceMemberWrites(
      ::llvm::MapVector<::mlir::Value, ReferenceWindows> &writes);
  /// Set while writing an aggregate back after one member changed, when that
  /// member's window is already recorded as written.
  bool memberWriteRecorded = false;
  /// Set while a write is lowered whose exact bits are recorded already.
  bool writtenBitsRecorded = false;
  /// The target of the assignment being lowered, and its value if that holds
  /// reals. `valid` gates it on in-bounds fixed-array steps. `named` is the
  /// enclosing part of the target that is stored through a reference of its
  /// own, if any.
  struct AssignedPart {
    const CapturedLValue *target = nullptr;
    ::mlir::Value value;
    ::mlir::Value valid;
    const CapturedLValue *named = nullptr;
  } assignedPart;
  /// The ordinals that select the part of `destination` that the assignment
  /// being lowered assigns. Null if it assigns `destination` whole, or if that
  /// holds no reals.
  ::mlir::DenseI64ArrayAttr getAssignedPart(const CapturedLValue &destination);
  /// Whether a write is loading the destination it updates.
  bool writingCapturedLValue = false;
  /// Whether the target of a plain assignment, which only writes it, is
  /// being captured.
  bool capturingWriteTarget = false;
  bool capturingUpdateTarget = false;
  /// Whether an lvalue of a subroutine call is being lowered under `@*`, so
  /// variables appearing in the call join its implicit event expression
  /// (IEEE 1800-2023 9.4.2.2) without changing `always_comb` (9.2.2.2.1).
  bool sensitiveImplicitEventWriteTarget = false;
  /// What a system call stores into in place of a destination that no
  /// reference names, and where that belongs.
  struct OutputCopy {
    CapturedLValue target;
    ::mlir::Value reference;
  };
  ::llvm::SmallVectorImpl<OutputCopy> *outputCopies = nullptr;
  /// The windows of each variable whose dynamic arrays the process replaces
  /// whole or changes with a built-in method. An element store also publishes
  /// its array whole, so implicit writes do not tell the two apart.
  ::llvm::DenseMap<::mlir::Value, ReferenceWindows> wholeContainerWrites;
  /// A member's conversion belongs to its read (6.11.2, 7.3.1). Preserve
  /// both views when a process reads the same storage through two names.
  struct ReadWindows {
    ReferenceWindows raw, converted;

    void record(SensitivityRead read) {
      (read.toBits ? converted : raw).emplace_back(read.offset, read.width);
    }
    bool readsWhole() const {
      return ::llvm::is_contained(raw,
                                  std::pair<uint64_t, uint64_t>{0, UINT64_MAX});
    }
    void append(const ReadWindows &other) {
      ::llvm::append_range(raw, other.raw);
      ::llvm::append_range(converted, other.converted);
    }
  };
  using EventReads = ::llvm::DenseMap<::mlir::Value, ReadWindows>;
  EventReads sensitivityReadWindows;
  /// An @* has its own reads, even when nested in another @* (9.4.2.2).
  EventReads *implicitEventReads = nullptr;
  /// Set while lowering the root of a constant selection, which records its
  /// own read window instead of the whole reference.
  bool selectionRecordsReadWindow = false;
  /// The checked receiver of the enclosing virtual port access (25.9).
  ModportAccess *modport = nullptr;
  ::mlir::Operation *topLevelWildcardControl = nullptr;
  ::mlir::Operation *topLevelAlwaysControl = nullptr;
  ::mlir::Operation *activeSampledClock = nullptr;
  bool observeNonblockingWrites = false;
  ::mlir::Value expressionPlaceholder;
  ::mlir::Value unboundedPlaceholder;
  ::mlir::Value lvalueReferencePlaceholder;
  bool continuousStore = false;
  // While projecting a delayed continuous assignment, collect converted
  // leaves instead of emitting independent stores and drives.
  struct ContinuousProjection {
    ::mlir::SmallVector<std::pair<::mlir::Value, ::mlir::Value>> stores;
    ::mlir::SmallVector<::mlir::Value> ignored;
  };
  ContinuousProjection *continuousProjection = nullptr;
  ::mlir::LogicalResult
  scheduleContinuousUpdate(ContinuousProjection &projection,
                           ::mlir::Location location, bool netDelay);
  bool sampleAssertionValues = false;
  /// The operand of a sampled value function (16.9.3), including a call
  /// explicitly written in an assertion.
  bool samplingFunctionOperand = false;
  /// The home of the assertion monitor being lowered, and where its waits
  /// resume.
  sim::EventRegion monitorHomeRegion = sim::EventRegion::Observed;
  sim::EventRegion monitorResumeRegion = sim::EventRegion::Observed;
  /// The expressions being lowered run only on some ticks of the assertion
  /// clock.
  bool conditionalAssertionEvaluation = false;
  /// The tick of its clock that an assertion monitor evaluates. Every tick
  /// advances the histories of the sampled value functions (IEEE 1800-2023
  /// 16.9.3), also one that `disable iff` cancels or where an operator does not
  /// evaluate the operand with the call. They are thus lowered in the blocks
  /// from `begin` to `end`, ahead of all else in the tick.
  struct SampledTick {
    ::mlir::Block *begin = nullptr;
    ::mlir::Block *end = nullptr;
    bool advancing = false;
    ::llvm::DenseMap<::mlir::Operation *, ::mlir::Value> results;
  };
  std::optional<SampledTick> sampledTick;
  bool sampleAssertionDefaults = false;
  /// IEEE 1800-2023 17.5: the statement controlled by a checker always_ff
  /// reads sampled values, except for the variables its event control names.
  ::mlir::Operation *checkerSampledStatement = nullptr;
  ::mlir::Operation *checkerSampledControl = nullptr;
  ::llvm::DenseSet<::mlir::Value> currentValueReferences;
  /// Whether reading `reference` while sampling assertion values reads its
  /// Preponed value. Only design storage is sampled; an automatic or local
  /// variable reads its current value (IEEE 1800-2023 16.5.1).
  bool isSampledReference(::mlir::Value reference);
  /// While set, a sampled static variable reads its sample from a strictly
  /// prior tick of `clock` instead of the current time slot (IEEE 1800-2023
  /// 16.9.3), so an expression over it denotes its past sampled value.
  struct ClockedHistoryStage {
    ::mlir::Operation *clock;
    ::mlir::Operation *gate;
    uint64_t depth;
    uint64_t age;
  };
  struct ClockedHistoryRead {
    ::mlir::SmallVector<ClockedHistoryStage, 2> stages;
  };
  std::optional<ClockedHistoryRead> clockedHistoryRead;
  struct ChainedClockedSource {
    uint64_t siteID;
    std::string key;
    uint64_t depth;
    uint64_t age;
    ::mlir::Type type;
    bool needsDefault = false;
    ::mlir::Operation *defaultExpression = nullptr;
    ::mlir::DictionaryAttr externalDescriptor = {};
  };
  struct PreparedClockedSample {
    uint64_t siteID;
    std::string key;
    ::mlir::Type type;
    bool needsDefault = false;
    bool stringHistory = false;
  };
  ::mlir::FailureOr<PreparedClockedSample> prepareAlternateClockSample(
      ::mlir::Operation *expression, ::mlir::DictionaryAttr externalDescriptor,
      const ChainedClockedSource *chainedSource,
      ::mlir::Operation *gateExpression, ::mlir::Operation *clock,
      uint64_t depth, ::mlir::Location location);
  ::mlir::FailureOr<::mlir::Value> lowerClockedHistoryStages(
      ::mlir::Operation *operand, ::mlir::DictionaryAttr externalDescriptor,
      ::llvm::ArrayRef<ClockedHistoryStage> stages, ::mlir::Location location);
  /// Whether a sampled rvalue selection addresses its base by reference, so
  /// that only the selected state range is sampled. A clocked sampler records
  /// whole variables, so clocked history selects from their values instead.
  bool selectsSampledReferences(::mlir::Operation *base) const;
  ::mlir::FailureOr<::mlir::Value>
  emitPreponedSampleRead(::mlir::OpBuilder &builder, ::mlir::Location location,
                         ::mlir::Value context, ::mlir::Value source,
                         ::mlir::Type type);
  struct AlternateClockSamplePlan {
    uint64_t id;
    uint64_t depth;
    ::mlir::Type type;
  };
  ::llvm::StringMap<AlternateClockSamplePlan> alternateClockSamplePlans;
  ::llvm::StringMap<::mlir::FlatSymbolRefAttr> sampledCallStubs;
  ::mlir::SmallVector<::mlir::Value> randomizeCandidateValues;
  std::string returnPath;
  ::mlir::SmallVector<std::string> copyOutPaths;
  struct LoopTargets {
    ::mlir::Block *breakTarget;
    ::mlir::Block *continueTarget;
    ::mlir::SmallVector<::mlir::Value> continueOperands;
    size_t controlDepth;
    size_t vpiFrameDepth;
  };
  ::mlir::SmallVector<LoopTargets> loopTargets;
  /// An expect action being lowered and the jump targets that enclose it.
  struct ExpectAction {
    ::mlir::Value monitorProcess;
    size_t loopDepth;
    size_t randSequenceDepth;
    size_t productionDepth;
    size_t controlDepth;
  };
  ::mlir::SmallVector<ExpectAction> expectActions;
  /// Moves this process to `region`, or by default to its own. `ended` is a
  /// process that has ended, so the wait for it does nothing else.
  void moveToRegion(::mlir::Value ended, sim::EventRegionAttr region,
                    ::mlir::Location location);
  /// The single emission of a production on a cycle of its randsequence's
  /// production graph (IEEE 1800-2023 18.17). A call stores the actuals in
  /// the formal slots, pushes the index of its resume block, and enters
  /// `entry`; `exit` pops that index and resumes the caller.
  struct RecursiveProductionBody {
    semantic::SVFrozenRandSeqProductionOp production;
    ::mlir::Block *entry = nullptr;
    ::mlir::Block *exit = nullptr;
    ::mlir::SmallVector<::mlir::Value> formalSlots;
    ::mlir::SmallVector<::mlir::Value> aliasStacks;
    ::mlir::Value resultSlot;
    ::mlir::SmallVector<::mlir::Block *> resumes;
    unsigned frame = 0;
  };
  /// One operand of a rand join (IEEE 1800-2023 18.17.5). `next` holds the
  /// join-wide index of the stream's next step, or -1 once the stream has
  /// finished, and `remaining` the number of its steps not yet run. Every
  /// step returns to `scheduler`; a prologue that finishes its production
  /// before the join starts continues at `initialized`.
  struct RandJoinStream {
    ::mlir::Value next;
    ::mlir::Value remaining;
    ::mlir::Value started;
    ::mlir::Block *initialized;
    ::mlir::Block *scheduler;
    ::mlir::SmallVector<::mlir::Block *> *steps;
  };
  struct RandSequenceContext {
    ::llvm::StringMap<semantic::SVFrozenRandSeqProductionOp> productions;
    ::mlir::Block *breakTarget;
    size_t controlDepth;
    size_t loopDepth;
    size_t productionDepth;
    /// The recursion component of each production on a cycle.
    ::llvm::StringMap<unsigned> recursiveComponents;
    ::llvm::StringMap<RecursiveProductionBody> recursiveBodies;
    ::mlir::SmallVector<std::string> pendingBodies;
    /// Frame 0 is the statement; each recursive body has its own frame. A
    /// frame's slots hold its activation state, which a call that can reenter
    /// the frame's body saves and restores.
    struct Frame {
      unsigned component;
      ::mlir::SmallVector<::mlir::Value> slots;
    };
    ::mlir::SmallVector<Frame> frames;
    unsigned currentFrame = 0;
    ::llvm::DenseMap<::mlir::Block *, unsigned> blockFrames;
    struct RecursiveCall {
      unsigned frame;
      unsigned component;
      ::mlir::Block *save;
      ::mlir::Block *resume;
      ::mlir::Block *restore;
    };
    ::mlir::SmallVector<RecursiveCall> recursiveCalls;
    /// Dominates every block of the statement and holds its slots.
    ::mlir::Block *slotBlock = nullptr;
    ::mlir::Value returnStack;
    ::mlir::SmallVector<::mlir::Value> aliasStacks;
  };
  ::mlir::SmallVector<RandSequenceContext, 1> randSequenceContexts;
  ::llvm::DenseMap<::mlir::SymbolRefAttr, ::mlir::Value>
      randSequenceAliasBindings;
  struct RandSequenceProductionReturn {
    ::mlir::Block *target;
    size_t controlDepth;
    ::mlir::Value resultReference{};
    struct CopyOut {
      CapturedLValue destination;
      ::mlir::Value formalReference;
      bool formalSigned;
      bool destinationSigned;
    };
    ::mlir::SmallVector<CopyOut> copyOuts;
  };
  ::mlir::LogicalResult
  copyRandSequenceOutputs(RandSequenceProductionReturn &production,
                          ::mlir::Location location);
  ::mlir::SmallVector<RandSequenceProductionReturn, 0>
      randSequenceProductionReturns;
  ::mlir::SmallVector<::llvm::DenseMap<::mlir::Operation *, ::mlir::Value>>
      randSequenceResultReferences;
  struct VPIFrameScope {
    ::mlir::Value activation;
    ::mlir::SmallVector<::mlir::Value> observedRefs;
  };
  ::mlir::SmallVector<VPIFrameScope> vpiFrameScopes;
  struct ControlScope {
    std::string path;
    uint64_t targetID;
    ::mlir::Value activation;
    ::mlir::Block *exit;
    std::optional<uint64_t> coverageBlockEventTargetID;
    size_t vpiFrameDepth;
  };
  ::mlir::SmallVector<ControlScope> controlScopes;
  ::llvm::StringMap<uint64_t> inheritedControlIDs;
  ::llvm::StringMap<uint64_t> assertionControlIDs;
  MonitorWait monitorWait;
  /// Whether conditionalEqual compares a value with an earlier one of the same
  /// expression, to find a change.
  bool comparesForChange = false;
  /// Whether an expression is evaluated that the source may not evaluate, so
  /// that its reads print no warning.
  bool readsSpeculatively = false;
  /// Whether the value of such a read is used after all, so that a missing
  /// entry needs its warning (IEEE 1800-2023 7.8.6). None means that it is not
  /// known.
  ::mlir::Value speculativeReadCounts;
  uint64_t nextForkOrdinal = 0;
  uint64_t nextRandomPlanOrdinal = 0;
  /// The result type of the randomize() plan being lowered for a function of
  /// its own. An early exit returns its default value to the caller, which
  /// polls for termination itself.
  ::mlir::Type randomPlanResult;
  /// The code-unit ID of a process outlined from source code with the prepared
  /// `id`. A randsequence production is lowered once for each of its uses, so
  /// a later use gets a hierarchy and an ID of its own.
  uint64_t getOutlinedUseID(uint64_t id, std::string &hierarchy);
  ::llvm::DenseMap<uint64_t, unsigned> outlinedUses;
  /// This process is outlined from a later use, and so is what it contains.
  bool repeatedUse = false;
  uint64_t nextPostponedOrdinal = 0;
  uint64_t nextPlaOrdinal = 0;
  bool invalidBindings = false;
  ::mlir::Operation *runtimePropagationControl = nullptr;
};

/// Drop the VPI declarations that `helper`, a process that evaluates an
/// assertion, passed on to the action blocks lowered from it. They belong to
/// the action blocks' own activations.
void dropCarriedVPILocals(sim::SimFuncOp helper);

} // namespace talos::simlowering

#endif // TALOS_LIB_CONVERSION_TALOSTOSIMULATION_LOWERUNIT_H
