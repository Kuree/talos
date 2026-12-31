//===- PrepareDesign.h - talos-sim-prepare-design on one module -*- C++ -*-===//
//
// The state of talos-sim-prepare-design on one module and the phases that
// freeze its semantic design into simulation units. Prepare.cpp runs the
// phases in order.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_LIB_CONVERSION_TALOSTOSIMULATION_PREPAREDESIGN_H
#define TALOS_LIB_CONVERSION_TALOSTOSIMULATION_PREPAREDESIGN_H

#include "Detail.h"
#include "PrepareCaptures.h"
#include "PrepareDeclarations.h"
#include "PrepareNetTopology.h"
#include "PrepareRandomFunctions.h"
#include "PrepareTopology.h"
#include "PrepareUnits.h"
#include "SemanticTypeIndex.h"
#include "talos/Runtime/SDFTable.h"

#include "mlir/IR/Builders.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/Support/LLVM.h"

#include "llvm/ADT/APSInt.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>

namespace talos {
struct TalosSimPrepareDesignPassOptions;
} // namespace talos

namespace talos::simlowering {

/// The work of talos-sim-prepare-design on one module: freezes its semantic
/// design, as talos-sim-prepare-inventory left it, into simulation units. The
/// pass builds one and runs it.
class DesignPreparation {
public:
  DesignPreparation(mlir::ModuleOp module,
                    const TalosSimPrepareDesignPassOptions &options);
  // Some members refer to other members.
  DesignPreparation(const DesignPreparation &) = delete;
  DesignPreparation &operator=(const DesignPreparation &) = delete;

  void run();

  /// Whether run() found the design invalid or could not prepare it.
  bool hasFailed() const { return passFailed; }

private:
  /// The compiler-owned cycle state of a static randc property.
  struct StaticRandCStatePaths {
    std::string key, position, domain;
  };
  struct NegativeTimingDelayedTerminalPlan {
    std::string sourcePath;
    DescriptorInfo source;
    uint64_t delayedStorage = UINT64_MAX;
    int64_t delayTicks = 0;
    std::string monitorSymbol;
  };
  struct TimingTerminal {
    std::string path;
    uint64_t rootWidth = 0;
    uint64_t low = 0;
    uint64_t width = 0;
    uint64_t lsb = 0;

    bool isWhole() const { return low == 0 && width == rootWidth; }
  };
  struct SimpleTimingPath {
    /// A module path, or the connection of an input port for an interconnect
    /// delay (32.4.4), which has no inputs and counts from its driver.
    mlir::Operation *declaration;
    mlir::SmallVector<TimingTerminal, 2> inputs;
    TimingTerminal output;
    bool full = false;
    int32_t polarity;
    bool edgeSensitive = false;
    int32_t edgeIdentifier = 0;
    int32_t edgePolarity = 0;
    mlir::SmallVector<int64_t, 12> delays;
    mlir::SmallVector<int64_t, 12> pulseRejectLimits;
    mlir::SmallVector<int64_t, 12> pulseErrorLimits;
    bool pulseOnDetect = false;
    bool pulseShowCancelled = false;
    mlir::Operation *condition = nullptr;
    bool ifnone = false;
    /// The row of the first input and this output in the table of SDF, or of
    /// the port for an interconnect delay.
    std::optional<uint32_t> sdfRow;
  };
  struct PreparedTimingPath {
    mlir::Operation *declaration;
    std::string outputPath;
    DescriptorInfo destination;
    uint64_t site = 0;
    /// What drives the output net from inside the module. Only the first rule of
    /// a site lists it.
    mlir::SmallVector<NetPathSource, 1> sources;
    /// The number of the module of the path, or -1.
    int64_t module = -1;
    uint64_t outputLow = 0;
    uint64_t outputWidth = 0;
    uint64_t outputRootWidth = 0;
    struct Input {
      std::string path;
      DescriptorInfo descriptor;
      uint64_t low = 0;
      uint64_t width = 0;
      uint64_t lsb = 0;
    };
    mlir::SmallVector<Input, 2> inputs;
    bool full = false;
    bool edgeSensitive = false;
    int32_t edgeIdentifier = 0;
    int32_t conditionKind = 0;
    int32_t conditionGroup = 0;
    std::optional<uint64_t> conditionNode;
    mlir::FlatSymbolRefAttr conditionEvaluator;
    mlir::SmallVector<int64_t, 12> delays;
    mlir::SmallVector<int64_t, 12> pulseReject;
    mlir::SmallVector<int64_t, 12> pulseError;
    bool pulseOnDetect = false;
    bool pulseShowCancelled = false;
  };
  struct CompatibleConcreteClass {
    semantic::SVClassTypeOp classType;
    unsigned depth;
  };
  using EffectiveConstraintGroup =
      mlir::SmallVector<semantic::SVConstraintBlockSymbolOp, 2>;
  struct RandomDomainPattern {
    llvm::APInt mask;
    llvm::APInt value;
  };
  struct RandomSubdomain {
    uint64_t offset;
    uint64_t width;
    mlir::SmallVector<RandomDomainPattern> patterns;
  };

  // The phases of run(), in order. A phase that fails calls
  // signalPassFailure(), directly or through abort(), and returns; run() then
  // stops.

  /// Sets the assertion declaration bodies aside. Then indexes the semantic
  /// design for the phases after it, in one walk: the semantic root, the
  /// symbol map, the enum declarations, whether there are timing checks, the
  /// source units, the number of matched trackers, the signals with explicit
  /// delayed copies, the primitive delays, which it sets aside, and the
  /// mailbox type index. Then checks the delays,
  /// user-defined primitive declarations and time scales of the source units
  /// and computes the design precision.
  void indexSemanticDesign();

  /// Makes a call of a built-in pre_randomize() or post_randomize() call the
  /// method that the built-in one calls, or marks it as one without effect.
  void resolveBuiltinRandomizeHook(semantic::SVCallExpressionOp call);

  /// Creates the design and points the builder into it, then the design's
  /// declarations: authored reflection names, covergroups, classes and the
  /// class-field attributes of coverpoint expressions, scopes, port aliases,
  /// interconnect types, storage descriptors (and the next free storage id),
  /// the runtime SDF calls, random constraint templates, randc cycle state
  /// (static structure members included), the default-sample snapshots of
  /// static variables read by sampled-value calls, and deferred-assertion
  /// epochs.
  void buildDesignShell();

  /// Declares storage of the design that no source name denotes, and returns
  /// its id.
  uint64_t declareInternalStorage(std::string path, mlir::StringRef label,
                                  mlir::Type type, mlir::Operation *source);

  /// Declares the storage through which the release of a variable has the
  /// assignment that drives it evaluated again, and records it on the
  /// assignments, the releases and the variables (IEEE 1800-2023 10.6.2). Part
  /// of buildDesignShell().
  void prepareReleases();

  /// Marks the calls in the arguments of sampled value functions that can be
  /// evaluated on the past values of their arguments (and external static
  /// reads), plus provably true $past gates (IEEE 1800-2023 16.5.1, 16.9.3).
  /// Runs after computeCaptureSets() inside materializeCodeUnits().
  void markRepeatableCalls();
  /// Whether the declaration of a static variable can give it a value other
  /// than the default of its type.
  bool hasDeclaredValue(mlir::Operation *symbol);

  /// Materializes the continuous driver map and prepares specify-block timing:
  /// delayed timing-check signals, source terminal drivers, module paths with
  /// PATHPULSE$ and SDF pulse limits, the 31.9.1 negative timing check repair,
  /// and the records of the sequence method matched.
  void prepareNetTopologyAndTiming();

  /// Reads the interconnect delays of input ports (32.4.4).
  void prepareInterconnectDelays();
  /// Prepares each module path and its SDF targets for registration.
  void prepareDriverDelays();
  void finishSDFTable();
  /// Marks the nets on which a path changes the drive later. `switched` are
  /// the outputs that a switch drives.
  void markDelayedNets(mlir::ArrayRef<uint64_t> outputs);

  /// Records the nets whose sole driver is a literal, for static initializers
  /// to fold; materializes the code-unit declarations with their procedural
  /// statements, scoped declarations, calls and VPI bindings; and creates the
  /// root initializer shell.
  void inventoryCodeUnits();

  /// Reads the frontend's frozen enum domains, then freezes randomization into
  /// each call before the semantic class and constraint declarations are
  /// erased: the enclosing `this` of unqualified class builtins, rand_mode and
  /// constraint_mode contracts, object RNG dispatch and the randomize()
  /// contracts, and static property selections.
  void freezeRandomization(
      mlir::ArrayRef<semantic::SVCallExpressionOp> semanticCalls);

  /// Freezes randsequence production graphs, gives each clocking input read
  /// that observes changes its own sample storage and allocates VPI delay
  /// cells; analyzes the captures of every code unit; then completes them:
  /// procedural locals and expression relations, VPI specify and attribute
  /// objects, timing-check limit cells, SDF call tables, the VPI delay
  /// captures, the read-only check of event evaluators,
  /// and the observers of computed procedural controls.
  void computeCaptureSets();

  /// Records each observer's final capture and dependency lists, and freezes
  /// the outlined evaluator of each path condition into its driver rule.
  void freezeFinalCaptures();

  /// Freezes what materialization would otherwise lose (virtual dispatch, call
  /// contracts in sampled expressions and synthesized constructor captures)
  /// and keeps the observers of sampled expressions alive through symbol DCE,
  /// then fills the function of each prepared code unit by moving or cloning
  /// its semantic body.
  void materializeCodeUnits();

  /// Synthesizes the code that no source statement spells out: the body of
  /// each extern fork/join interface task, a shared helper for each plain
  /// randomize() plan that several calls use, and implicit constructors; then
  /// declares each class method for dispatch (slot and signature when
  /// virtual) and links it to its implementation.
  void synthesizeCodeUnits();

  /// Materializes one resolution process per user-defined net, the timer-skew
  /// helpers of timing-check coordinators, the monitor and commit helper that
  /// publish each delayed terminal of a negative timing check, a fresh
  /// synchronization object for each event slot in unpacked arrays and
  /// structures, and the attachment of each runtime net delay evaluator; and
  /// points the root builder at the root initializer.
  void materializeNetsAndTimers();

  /// Fills the root initializer: runs the static initializers and initializes
  /// the delayed copies of negative timing checks, spawns every root process in
  /// the order time zero requires, adds the virtual dispatch edges that symbol
  /// reachability needs, and retains the coverage symbols.
  void fillRootInitializer();

  /// Records that the pass fails. The pass reports it after run() returns.
  void signalPassFailure() { passFailed = true; }
  /// Every frozen delay must be a whole number of design ticks.
  mlir::DenseI64ArrayAttr delayTicks(llvm::ArrayRef<int64_t> values) {
    llvm::SmallVector<int64_t, 12> ticks;
    for (int64_t fs : values) {
      if (fs < 0 || uint64_t(fs) % designPrecisionFs)
        return {};
      ticks.push_back(uint64_t(fs) / designPrecisionFs);
    }
    return builder.getDenseI64ArrayAttr(ticks);
  }
  /// The field of an unpacked structure type with the given index, or null.
  mlir::Operation *getRandomStructureField(mlir::Type type, unsigned ordinal);
  /// Erases the partially built design and fails the pass. Any failure after
  /// the design exists leaves a partially built design behind, so every exit
  /// erases it rather than emitting half-lowered IR.
  void abort() {
    design.erase();
    signalPassFailure();
  }
  uint64_t getScopeId(mlir::Operation *operation) {
    return scopes.lookup(operation);
  }
  mlir::Operation *resolveDirectCallee(semantic::SVCallExpressionOp call) {
    return preparedUnits.resolveDirectCallee(call, semanticSymbols);
  }
  /// The classes from the root base class down to `leaf`, cached per class.
  mlir::LogicalResult collectClassHierarchy(
      semantic::SVClassTypeOp leaf,
      mlir::SmallVectorImpl<semantic::SVClassTypeOp> &hierarchy,
      mlir::StringRef purpose);
  /// The concrete classes compatible with `declaredClass`, cached per class.
  mlir::FailureOr<mlir::SmallVector<CompatibleConcreteClass>>
  getCompatibleConcreteClasses(semantic::SVClassTypeOp declaredClass,
                               mlir::StringRef purpose);

  // Randomization.
  mlir::LogicalResult bindInterfaceObjectCalls(
      mlir::SmallVectorImpl<semantic::SVCallExpressionOp> &calls);
  mlir::FailureOr<RandomConstraintCallTarget>
  resolveConstraintHelperReceiver(semantic::SVCallExpressionOp call,
                                  semantic::SVSubroutineSymbolOp target,
                                  mlir::Operation *receiver);
  /// The number of base classes of the class that declares a constraint block,
  /// and the place of the block in that class. Blocks of one object that come
  /// later here have the higher priority (IEEE 1800-2023 18.5.13.1).
  ::llvm::DenseMap<::mlir::Operation *, std::pair<size_t, size_t>>
      constraintDeclarationOrder;
  void collectEffectiveConstraints(
      mlir::ArrayRef<semantic::SVClassTypeOp> hierarchy,
      mlir::SmallVectorImpl<EffectiveConstraintGroup> &groups);
  bool isConstraintModeFixed(const EffectiveConstraintGroup &group);
  bool isRandModeFixed(semantic::SVClassPropertySymbolOp property);
  bool isRandModeFixedByClass(semantic::SVClassPropertySymbolOp property);
  /// The same for leaf `leaf`, in declaration order, of the array that
  /// `structurePath` selects in `property`, or of `property` itself for an
  /// empty path.
  bool isRandModeFixed(semantic::SVClassPropertySymbolOp property,
                       llvm::ArrayRef<int64_t> structurePath, uint64_t leaf);
  /// The leaves of `array` that `selects`, from the outermost dimension on,
  /// select: the first leaf and their number. All leaves in a dimension whose
  /// index is not a constant.
  std::pair<uint64_t, uint64_t>
  getSelectedLeaves(mlir::Type array,
                    llvm::ArrayRef<mlir::Operation *> selects);
  /// Whether `call` of rand_mode() or constraint_mode() can switch something
  /// off: it has an argument that is not the constant 1.
  bool canDisable(semantic::SVCallExpressionOp call);
  /// The spelling of the constant symbol that `value` names.
  std::optional<llvm::StringRef> getReferencedConstant(mlir::Operation *value);
  mlir::FailureOr<mlir::SmallVector<int64_t>> collectStaticConstraintStorages(
      mlir::ArrayRef<EffectiveConstraintGroup> groups, mlir::Location location);
  mlir::ArrayAttr randomDomains(mlir::ArrayRef<RandomSubdomain> domains);
  mlir::FailureOr<mlir::SmallVector<RandomDomainPattern>>
  buildWholeDomain(mlir::Type type, mlir::Location location);
  mlir::LogicalResult
  collectRandomSubdomains(mlir::Type type, uint64_t baseOffset,
                          mlir::SmallVectorImpl<RandomSubdomain> &result,
                          mlir::Location location);
  mlir::FailureOr<bool>
  hasObservableRandomizationBehavior(semantic::SVClassTypeOp classType);
  std::optional<llvm::APSInt> getBoundedRandomSize(
      mlir::ArrayRef<mlir::Operation *> activeRoots,
      llvm::function_ref<bool(mlir::Operation *)> isSizeOperand,
      llvm::function_ref<std::optional<mlir::StringRef>(mlir::Operation *)>
          referencedConstant);
  bool freezeScopeRandomizeContract(
      semantic::SVCallExpressionOp call,
      mlir::SmallVector<mlir::Operation *> callChildren);
  mlir::Operation *createEnclosingThis(mlir::Operation *user);

  /// Makes the caller's `this` explicit where the inline constraints
  /// `constraints` name a member of the caller: a method that no class in
  /// `randomized` has, or a member that local:: qualifies.
  mlir::LogicalResult
  bindCallerNames(mlir::Operation *constraints,
                  llvm::ArrayRef<semantic::SVClassTypeOp> randomized,
                  mlir::Operation *randomizedObject);
  bool freezeRandomizeContract(semantic::SVCallExpressionOp call);
  /// Count the plans that a dispatch of the current randomize() call on the
  /// class of the object at `path` adds. Fails above maxArrayAlternatives if
  /// an element of an array of objects multiplies them.
  mlir::LogicalResult countArrayAlternatives(mlir::ArrayAttr path,
                                             uint64_t alternatives,
                                             mlir::Location location);
  bool freezeRandModeContract(semantic::SVCallExpressionOp call);
  bool freezeConstraintModeContract(semantic::SVCallExpressionOp call);
  bool freezeObjectRandomDispatch(semantic::SVCallExpressionOp call);

  // Capture sets and call contracts.
  bool
  usesContextStorage(mlir::Operation *source,
                     const std::pair<std::string, DescriptorInfo> &capture);
  mlir::ArrayAttr sortedPaths(const llvm::StringSet<> &set);
  mlir::ArrayAttr readCaptureAttributes(mlir::Operation *source);
  mlir::ArrayAttr writtenCaptureAttributes(mlir::Operation *source);
  mlir::ArrayAttr containerReadCaptureAttributes(mlir::Operation *source);
  mlir::ArrayAttr calleeCaptureAttributes(mlir::Operation *source);
  mlir::ArrayAttr virtualInterfaceMembers(
      const llvm::DenseMap<mlir::Operation *, llvm::StringSet<>> &units,
      llvm::DenseMap<mlir::Operation *, mlir::ArrayAttr> &cache,
      mlir::Operation *source);
  mlir::LogicalResult
  freezeRandomizeHookCaptures(semantic::SVCallExpressionOp call);
  void freezeCallContract(semantic::SVCallExpressionOp call);

  // Constructors.
  mlir::FlatSymbolRefAttr
  constructorSymbolFor(semantic::SVClassTypeOp classType);
  mlir::Operation *
  constructorCaptureSourceFor(semantic::SVClassTypeOp classType);

  // The operands that bind a code unit's captures where the root initializer
  // or a net delay evaluator calls it.
  mlir::FailureOr<mlir::SmallVector<mlir::Value>>
  materializeRootOperands(PreparedUnit &unit, mlir::OpBuilder &bindingBuilder,
                          mlir::Value bindingContext);

  mlir::ModuleOp module;
  const bool optimizePartialOutputs;
  const bool optimizeInputNets;
  const bool preserveVPIMethodBindings;
  const bool preserveVPIBoxBindings;
  const bool enableVPITimingWrites;
  const bool preserveVPIFrames;
  bool passFailed = false;

  /// The assertion declaration bodies, which indexSemanticDesign takes out of
  /// the module.
  mlir::Block assertionMetadata;
  /// The mailbox type index, from indexSemanticDesign.
  std::optional<simlowering::SemanticTypeIndex> semanticTypes;
  /// Makes semanticTypes the current type index while this object lives.
  std::optional<simlowering::ScopedSemanticTypeIndex> semanticTypeScope;
  mlir::MLIRContext *context = module.getContext();
  semantic::SVRootSymbolOp semanticRoot;
  /// The semantic symbols by name, from indexSemanticDesign.
  llvm::StringMap<mlir::Operation *> semanticSymbols;
  llvm::DenseMap<std::pair<mlir::Type, unsigned>, mlir::Operation *>
      randomStructureFields;
  bool indexedRandomStructureFields = false;
  /// The (owner, delay) pairs of the primitive delays that indexSemanticDesign
  /// takes out of the design.
  mlir::SmallVector<std::pair<mlir::Operation *, mlir::Operation *>>
      primitiveAuthoredDelays;
  /// Owns the primitive delays that indexSemanticDesign takes out of the
  /// design.
  std::unique_ptr<mlir::Block> delayExpressions;
  bool invalid = false;
  // From indexSemanticDesign.
  mlir::SmallVector<mlir::Operation *> sourceUnits;
  unsigned matchedTrackers = 0;
  llvm::StringSet<> explicitDelayedSources;
  llvm::DenseMap<mlir::Type, semantic::SVEnumTypeOp> enumDeclarations;
  bool hasTimingChecks = false;
  bool hasTimingPaths = false;
  uint64_t designPrecisionFs = std::numeric_limits<uint64_t>::max();

  // The design shell and its declarations.
  sim::SimDesignOp design;
  mlir::OpBuilder builder = mlir::OpBuilder(context);
  PreparedClassDeclarations classes;
  mlir::SmallVector<semantic::SVClassTypeOp> &classSources = classes.sources;
  llvm::DenseMap<mlir::Operation *, mlir::StringAttr> &classSymbols =
      classes.symbols;
  llvm::DenseMap<mlir::Operation *, mlir::FlatSymbolRefAttr>
      &classFieldSymbols = classes.fieldSymbols;
  llvm::DenseMap<mlir::Operation *, mlir::FlatSymbolRefAttr>
      &randcKeyFieldSymbols = classes.randcKeyFieldSymbols;
  llvm::DenseMap<mlir::Operation *, mlir::FlatSymbolRefAttr>
      &randcPositionFieldSymbols = classes.randcPositionFieldSymbols;
  llvm::DenseMap<mlir::Operation *, mlir::FlatSymbolRefAttr>
      &randcDomainFieldSymbols = classes.randcDomainFieldSymbols;
  llvm::DenseMap<mlir::Operation *, mlir::FlatSymbolRefAttr>
      &classMethodSymbols = classes.methodSymbols;
  llvm::DenseMap<mlir::Operation *, mlir::FlatSymbolRefAttr>
      &implicitConstructorSymbols = classes.implicitConstructorSymbols;
  llvm::DenseMap<mlir::Operation *, uint64_t> &virtualMethodSlots =
      classes.virtualMethodSlots;
  llvm::DenseMap<mlir::Operation *, uint64_t> &virtualMethodSignatures =
      classes.virtualMethodSignatures;
  llvm::StringMap<semantic::SVClassTypeOp> &semanticClasses =
      classes.semanticClasses;
  PreparedScopeDeclarations scopes;
  PreparedPortAliases portAliases;
  PreparedScopedDeclarations scopedDeclarations;
  PreparedConcurrentAssertions assertions;
  llvm::DenseMap<mlir::Operation *, mlir::FlatSymbolRefAttr> primitiveTerminals;
  llvm::StringMap<DescriptorInfo> descriptors;
  llvm::DenseMap<mlir::Operation *, StaticRandCStatePaths>
      staticRandCStatePaths;
  uint64_t nextStorageId = 0;
  mlir::SmallVector<semantic::SVCallExpressionOp> runtimeSDFCalls;
  mlir::SmallVector<NegativeTimingDelayedTerminalPlan> negativeTimingTerminals;

  // Timing.
  bool negativeChecksEnabled = false;
  ContinuousDriverMap continuousDrivers;
  /// Filled only if a module path needs it.
  NetNameTopology netNames;
  llvm::StringMap<mlir::SmallVector<SimpleTimingPath, 2>> simpleTimingPaths;
  llvm::DenseSet<mlir::Operation *> solvedNegativeCorners;
  /// The distribution items with a warning, as each randomize() call prepares
  /// the constraints again.
  llvm::DenseSet<mlir::Location> warnedDistributionItems;

  /// What later calls of $sdf_annotate can change, and the interconnect delays
  /// of those at the start (IEEE 1800-2023 clause 32).
  std::optional<sdf::Table> sdfTable;

  // Static initialization and the code-unit inventory.
  llvm::DenseMap<mlir::Operation *, mlir::StringAttr> staticLiteralNets;
  PreparedUnits preparedUnits;
  mlir::SmallVector<PreparedUnit> &units = preparedUnits.units;
  llvm::DenseMap<mlir::Operation *, std::string> &directCalleeNames =
      preparedUnits.directCalleeNames;
  llvm::DenseMap<mlir::Operation *, sim::SimCodeUnitDeclOp>
      &codeUnitDeclarations = preparedUnits.declarations;
  uint64_t rootCodeUnitID = 0;
  sim::SimFuncOp rootInitializer;
  llvm::DenseMap<mlir::Operation *, mlir::SmallVector<semantic::SVClassTypeOp>>
      classHierarchyCache;
  llvm::DenseMap<mlir::Operation *, mlir::SmallVector<CompatibleConcreteClass>>
      compatibleConcreteClassCache;

  // Randomization.
  // IEEE 1800-2023 18.9: every constraint block starts enabled and only
  // constraint_mode() can disable it. A named-block call reaches the effective
  // block of that name. A class-wide call reaches every block of an object
  // whose class derives from the receiver's static class: the blocks declared
  // in that class, its ancestors and its descendants.
  llvm::DenseMap<mlir::Operation *, llvm::StringSet<>>
      modeControlledClassBlocks;
  llvm::DenseMap<mlir::Operation *, llvm::StringSet<>>
      modeControlledAncestorBlocks;
  llvm::SmallPtrSet<mlir::Operation *, 8> modeControlledClasses;
  llvm::SmallPtrSet<mlir::Operation *, 8> modeControlledAncestors;
  // IEEE 1800-2023 18.8: every rand/randc property starts active and only a
  // modifying rand_mode() call can disable it.
  struct RandModeSelection {
    /// The member of a structure, or the structure itself if empty.
    llvm::SmallVector<int64_t, 2> structurePath;
    /// The leaves of an array, in declaration order.
    uint64_t firstLeaf = 0;
    uint64_t leafCount = UINT64_MAX;
  };
  llvm::DenseMap<mlir::Operation *, llvm::SmallVector<RandModeSelection, 1>>
      randModeControlledProperties;
  llvm::SmallPtrSet<mlir::Operation *, 8> randModeControlledClasses;
  llvm::SmallPtrSet<mlir::Operation *, 8> randModeControlledAncestors;
  llvm::DenseMap<mlir::Type, mlir::SmallVector<llvm::APInt>> enumValues;
  llvm::DenseMap<mlir::Type, mlir::ArrayAttr> frozenEnumDomains;
  llvm::DenseSet<mlir::Type> ambiguousFrozenEnumDomains;
  static constexpr size_t maxRandomDomainPatterns = 4096;
  llvm::DenseMap<mlir::Operation *, bool> randomizationBehaviorCache;
  /// Each plan is compiled on its own.
  static constexpr uint64_t maxArrayAlternatives = 256;
  uint64_t randomizeAlternativeCount = 0;
  bool randomizeAlternativesRefused = false;

  // Capture sets and call contracts.
  DumpVarsCoverage dumpCoverage;
  PreparedCaptures preparedCaptures;
  llvm::DenseMap<uint64_t, mlir::DenseI64ArrayAttr> primitiveDelayCells;
  llvm::DenseMap<uint64_t, mlir::FlatSymbolRefAttr> undelayedWritableGates;
  llvm::DenseMap<mlir::StringAttr, mlir::DenseI64ArrayAttr>
      timingCheckDelayCells;
  llvm::DenseMap<mlir::Operation *,
                 mlir::SmallVector<std::pair<std::string, DescriptorInfo>>>
      &unitCaptures = preparedCaptures.descriptors;
  llvm::DenseMap<mlir::Operation *, llvm::StringSet<>> &unitReadCaptures =
      preparedCaptures.readDescriptors;
  llvm::DenseMap<mlir::Operation *, llvm::StringSet<>> &unitWrittenCaptures =
      preparedCaptures.writtenDescriptors;
  llvm::DenseMap<mlir::Operation *, mlir::SmallVector<PreparedLocal>>
      &unitLocals = preparedCaptures.locals;
  llvm::DenseMap<mlir::Operation *, mlir::SmallVector<PreparedConstant>>
      &unitConstants = preparedCaptures.constants;
  llvm::DenseMap<mlir::Operation *, mlir::SmallVector<PreparedLocal>>
      &observerLocalCaptures = preparedCaptures.observerLocals;
  llvm::DenseMap<mlir::Operation *, mlir::SmallVector<PreparedLocal>>
      &observerValueCaptures = preparedCaptures.observerValues;
  llvm::DenseMap<mlir::Operation *, llvm::StringSet<>> &observerReadLocals =
      preparedCaptures.observerReadLocals;
  llvm::DenseSet<mlir::Operation *> &indirectRefTasks =
      preparedCaptures.indirectRefTasks;
  llvm::DenseMap<uint64_t, mlir::Operation *> timingConditions;
  /// The root initializer registers each rule before the first input drive.
  mlir::SmallVector<PreparedTimingPath, 0>
      preparedTimingPaths;
  // Each callee's sorted capture path lists, built once after the capture sets
  // are final: a callee has many call sites.
  llvm::DenseMap<mlir::Operation *, mlir::ArrayAttr> readCaptureCache,
      writtenCaptureCache, containerReadCaptureCache, calleeCaptureCache,
      virtualInterfaceReadCache;
  llvm::SetVector<mlir::Attribute> retainedCoverageSymbols;

  // Code-unit functions and the root initializer's builder.
  llvm::DenseMap<mlir::Operation *, sim::SimFuncOp> unitFunctions;
  mlir::OpBuilder rootBuilder = mlir::OpBuilder(context);
  mlir::Value simContext;
};

// Shared by talos-sim-prepare-inventory and indexSemanticDesign, defined in
// PrepareDesignIndex.cpp.

/// Moves the module's assertion declaration bodies, in order, to the end of
/// `into`. They supply reflection of the written syntax and stay out of
/// process, event monitor and capture inventories.
void setAsideAssertionBodies(mlir::ModuleOp module, mlir::Block &into);

/// Checks that each (owner, delay) pair is the one authored delay of a
/// primitive instance or instance array, then moves the delays, in order, to
/// the end of `into`. The authored delays are a source-only inventory, kept
/// out of primitive terminal discovery, capture analysis and actor bodies.
mlir::LogicalResult setAsidePrimitiveDelays(
    llvm::ArrayRef<std::pair<mlir::Operation *, mlir::Operation *>> delays,
    mlir::Block &into);

// Helpers shared by the phase files, defined in Prepare.cpp.

/// The first operation of the first block of `operation`'s first region, or
/// null.
mlir::Operation *getFirstChild(mlir::Operation *operation);

/// The value of `attribute` when its sign bit is clear and the value fits in
/// 64 bits; nullopt otherwise, also for a null attribute.
std::optional<uint64_t> getUnsigned64(mlir::IntegerAttr attribute);

/// Whether `reference` names storage that the nearest enclosing assignment or
/// increment/decrement operator writes: the named or hierarchical value of the
/// destination, at the base of its member, element and range selects or within
/// its concatenations. A reference in an index or a right-hand side is not
/// written.
bool isWrittenResolutionReference(mlir::Operation *reference);

/// The DPI identity of a C identifier: its stable hash folded to 32 bits, never
/// zero.
uint32_t getStableDPIID(mlir::StringRef cIdentifier);

} // namespace talos::simlowering

#endif // TALOS_LIB_CONVERSION_TALOSTOSIMULATION_PREPAREDESIGN_H
