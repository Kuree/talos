//===- ConcurrentAssertionLowering.h - Lowering an assertion ----*- C++ -*-===//
//
// The state of lowering one concurrent assertion statement, the phases that
// emit its monitor, and the sequence shapes they compile it to.
// LowerUnitConcurrent.cpp holds run(), which calls the phases in order; the
// others live in the LowerUnitConcurrent*.cpp files.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_LIB_CONVERSION_TALOSTOSIMULATION_CONCURRENTASSERTIONLOWERING_H
#define TALOS_LIB_CONVERSION_TALOSTOSIMULATION_CONCURRENTASSERTIONLOWERING_H

#include "LowerUnit.h"
#include "PropertyAutomaton.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"

#include "llvm/ADT/DenseMap.h"

#include <map>
#include <optional>
#include <string>
#include <utility>

namespace talos::simlowering {

struct FiniteSequenceWindows {
  struct Term {
    mlir::Operation *predicate;
    unsigned minDelay;
    unsigned maxDelay;
  };
  mlir::SmallVector<Term> terms;
  unsigned horizon = 1;
};

/// One deterministic bounded sequence. Each clock age contains the boolean
/// expressions that must all hold at that age. Empty ages represent ## gaps.
struct FixedSequenceAge {
  struct CaseGuard {
    mlir::Operation *selector = nullptr;
    mlir::Operation *label = nullptr;
    bool negated = false;
  };

  mlir::SmallVector<mlir::Operation *, 2> predicates;
  mlir::SmallVector<mlir::Operation *, 2> negatedPredicates;
  mlir::SmallVector<CaseGuard, 2> caseGuards;
  mlir::SmallVector<mlir::Operation *, 2> matchItems;
};

struct FirstMatchGroupComponent {
  mlir::Operation *operation = nullptr;
  uint64_t activation = 0;

  bool operator==(const FirstMatchGroupComponent &other) const {
    return operation == other.operation && activation == other.activation;
  }
};

/// A successful trace crossing `age` selects this first_match group and
/// cancels the group's alternatives that would end later. `groupPath` starts
/// with the first_match operation, records enclosing expanded assertion
/// invocation sites, and adds deterministic Cartesian activation components
/// when a ranged prefix can start the same suffix more than once. This keeps
/// both distinct syntax scopes and distinct dynamic activations independent
/// without relying on allocator ordering or runtime temporal objects.
struct FirstMatchBoundary {
  mlir::SmallVector<FirstMatchGroupComponent, 4> groupPath;
  uint64_t age = 0;
};

struct FixedSequence {
  mlir::SmallVector<FixedSequenceAge, 8> ages;
  mlir::SmallVector<FirstMatchBoundary, 2> firstMatchBoundaries;
  /// This trace matches over zero clock ticks. It may participate in the
  /// positive-delay concatenation rewrites from IEEE 1800 empty-match rules,
  /// but it cannot itself be promoted to a property.
  bool emptyMatch = false;
  bool vacuousSuccess = false;
  /// An intrinsic property completion strength carried by bounded temporal
  /// unary operators. std::nullopt means that an unqualified sequence uses
  /// the enclosing directive's default strength.
  std::optional<bool> intrinsicEndStrong;
  /// True even when Boolean composition makes `intrinsicEndStrong` equal to
  /// the directive-default sentinel. This preserves the fact that a temporal
  /// unary contributed a phase-sensitive completion rule.
  bool hasIntrinsicEndStrength = false;
  /// This trace represents the empty match of a mixed nonoverlapped
  /// antecedent. Its consequent starts on the current tick rather than after
  /// the ordinary nonempty-match handoff. The marker is introduced only after
  /// fixed-sequence compilation, so it cannot leak into general composition.
  bool currentTickConsequentStart = false;
};

/// One nonempty maximal clocked subsequence in the deliberately small
/// multi-clock slice below. `delay` is the handoff from the preceding stage,
/// or from the directive clock for the first stage: exact ##0, ##1 to the
/// nearest strictly later tick, or (`kAtOrAfterTick`) the nearest tick at or
/// after, as an overlapped implication's consequent starts. A ##0 stage never
/// owns persistent state: it is fused into the current occurrence cohort. The
/// other stages retain an aggregate token count.
struct MultiClockSequenceStage {
  static constexpr uint8_t kAtOrAfterTick = 2;
  mlir::Operation *clock = nullptr;
  mlir::SmallVector<mlir::Operation *, 2> predicates;
  uint8_t delay = 0;
  /// A mismatch in an implication antecedent stage is a vacuous success.
  bool antecedent = false;
  mlir::SmallVector<mlir::Operation *, 2> matchItems;
};

struct MultiClockSequence {
  mlir::SmallVector<MultiClockSequenceStage, 4> stages;
  bool changesClock = false;
  bool hasLeadingDelay = false;
  bool implication = false;
  // The two terminal properties consume their own first eligible clock.
  std::optional<size_t> terminalConjunction;
};

/// A common persistent repetition shape compiled to an aggregate token DFA.
/// `entry` is the deterministic bounded prefix ending at the first clock where
/// `term` is sampled. A terminal term, when present, is sampled one clock after
/// each eligible goto/nonconsecutive endpoint.
struct PersistentRepetitionSequence {
  FixedSequence entry;
  FixedSequenceAge term;
  FixedSequenceAge terminal;
  semantic::SVSequenceRepetitionKind kind =
      semantic::SVSequenceRepetitionKind::Consecutive;
  uint64_t minimum = 0;
  uint64_t maximum = 0;
  bool unbounded = false;
  bool hasTerminal = false;
};

/// A common unbounded property-until form. Every clock starts a new property
/// attempt, but for one-cycle boolean operands all live attempts have the same
/// future transition. The generated monitor can therefore retain one exact
/// token count instead of one process or one state bit per attempt.
struct PersistentUntilProperty {
  FixedSequenceAge left;
  FixedSequenceAge right;
  semantic::SVAssertionBinaryOperator kind =
      semantic::SVAssertionBinaryOperator::Until;
  bool inclusive = false;
  bool strong = false;
};

/// A common unbounded unary property over one Boolean clock sample. Every
/// clock starts one evaluation attempt. Attempts younger than `minimum` are
/// represented by one bounded warm-up age bitset; all eligible attempts share
/// one exact live count because they observe the same future Boolean value.
struct PersistentUnaryProperty {
  FixedSequenceAge operand;
  semantic::SVAssertionUnaryOperator kind =
      semantic::SVAssertionUnaryOperator::Always;
  uint64_t minimum = 0;
  bool eventually = false;
};

/// A deterministic bounded prefix followed by one unbounded delay and one
/// Boolean terminal. Prefix attempts remain a compact age bitset, the last M
/// delay slots are another bitset, and every older attempt shares one exact
/// eligible count. This preserves cover-sequence match multiplicity without
/// expanding an infinite family of traces.
struct PersistentDelaySequence {
  FixedSequence prefix;
  FixedSequenceAge terminal;
  uint64_t minimum = 0;
};

using FixedSequenceAlternatives = mlir::SmallVector<FixedSequence, 4>;

// Helpers defined in LowerUnitConcurrent.cpp and shared by the
// LowerUnitConcurrent*.cpp files.

/// The runtime's Preponed event of the simulation `context`.
mlir::Value createPreponedSnapshotEvent(mlir::OpBuilder &builder,
                                        mlir::Location location,
                                        mlir::Value context);

/// Adds `evaluator` to the observer requests `name` of `function`, once.
void appendObserverRequest(sim::SimFuncOp function, schedule::Field name,
                           mlir::FlatSymbolRefAttr evaluator);

/// One attempt at lowering a concurrent assertion statement, over the
/// UnitLowering that emits the code. lowerConcurrentAssertionImpl makes one per
/// attempt and runs it once; lowerConcurrentAssertion may try a statement
/// twice, without and then with the property automaton.
class ConcurrentAssertionLowering {
public:
  ConcurrentAssertionLowering(UnitLowering &unit,
                              semantic::SVConcurrentAssertionStatementOp op,
                              bool useAutomaton)
      : unit(unit), function(unit.function), builder(unit.builder),
        expressionCaptures(unit.expressionCaptures),
        proceduralAssertionEpoch(unit.proceduralAssertionEpoch),
        nonFlushingSuspensions(unit.nonFlushingSuspensions),
        proceduralAssertionLabels(unit.proceduralAssertionLabels),
        values(unit.values), lvalues(unit.lvalues),
        descriptorIDs(unit.descriptorIDs),
        activeSampledClock(unit.activeSampledClock),
        sampleAssertionValues(unit.sampleAssertionValues),
        monitorHomeRegion(unit.monitorHomeRegion),
        monitorResumeRegion(unit.monitorResumeRegion),
        conditionalAssertionEvaluation(unit.conditionalAssertionEvaluation),
        nextForkOrdinal(unit.nextForkOrdinal), op(op),
        useAutomaton(useAutomaton), location(getSemanticLocation(op)) {}

  /// Whether run() failed because the property is too large for the automaton.
  bool isAutomatonTooLarge() const { return automatonTooLarge; }

  mlir::LogicalResult run();

  /// Advances, on each tick that `disable iff` cancels, the sampled value
  /// histories that an enabled tick advances. Call once run() has built the
  /// monitor.
  mlir::LogicalResult advanceDisabledTickHistories();

private:
  // The phases of run(), in the order it calls them.

  // Compiles the property automaton when the property needs one, and finds the
  // statement's procedural kind and its current epoch.
  mlir::LogicalResult classifyStatement();
  // A procedural statement outside its attempt.
  mlir::LogicalResult lowerProceduralStatement();
  // An expect statement outside its monitor.
  mlir::LogicalResult lowerExpect();
  // Assertion and action control, disable, clocks, local instances and global
  // future calls.
  mlir::LogicalResult prepareAttemptControl();
  // A property with global future sampled value calls.
  mlir::LogicalResult lowerGlobalFutureCalls();
  // The property's abort, negation, strengths, implication, sequences,
  // persistent forms and match calls.
  mlir::LogicalResult analyzeProperty();
  // The monitor of an expect statement.
  mlir::LogicalResult lowerExpectMonitor();
  // Monitor state, disable observers and reports.
  mlir::LogicalResult prepareMonitorState();
  // The attempt of a procedural statement.
  mlir::LogicalResult lowerProceduralAttempt();
  // A sequence with delay windows.
  mlir::LogicalResult lowerWindowSequence();
  // A property the automaton executes.
  mlir::LogicalResult lowerAutomaton();
  // Strength overrides and the asynchronous abort.
  mlir::LogicalResult prepareStrengthAndAbort();
  // A persistent delay sequence.
  mlir::LogicalResult lowerPersistentDelay();
  // A persistent unary property.
  mlir::LogicalResult lowerPersistentUnary();
  // A persistent until property.
  mlir::LogicalResult lowerPersistentUntil();
  // A persistent repetition.
  /// Whether `value`, whose truth is `truth`, is known to be zero.
  mlir::FailureOr<mlir::Value>
  lowerKnownFalse(mlir::Value value, mlir::Value truth, mlir::Location at);
  mlir::LogicalResult lowerPersistentRepetition();
  // A multiclocked attempt.
  mlir::LogicalResult lowerMultiClock();
  // An implication whose antecedent branches.
  mlir::LogicalResult lowerBranchingAntecedent();
  // A branching sequence or consequent.
  mlir::LogicalResult lowerBranchingSequence();
  // A monitor with local variables.
  mlir::LogicalResult lowerLocalMonitor();
  // The single-clock monitor.
  mlir::LogicalResult lowerSingleClockMonitor();

  UnitLowering &unit;
  // The UnitLowering state the lowering reads and writes, by its own names.
  sim::SimFuncOp &function;
  mlir::OpBuilder &builder;
  llvm::DenseMap<mlir::Operation *, mlir::Value> &expressionCaptures;
  mlir::Value &proceduralAssertionEpoch;
  llvm::SmallPtrSet<mlir::Operation *, 2> &nonFlushingSuspensions;
  llvm::DenseMap<mlir::Operation *, mlir::StringRef> &proceduralAssertionLabels;
  llvm::StringMap<mlir::Value> &values;
  llvm::StringMap<mlir::Value> &lvalues;
  llvm::StringMap<uint64_t> &descriptorIDs;
  mlir::Operation *&activeSampledClock;
  bool &sampleAssertionValues;
  sim::EventRegion &monitorHomeRegion;
  sim::EventRegion &monitorResumeRegion;
  bool &conditionalAssertionEvaluation;
  uint64_t &nextForkOrdinal;
  // The statement being lowered.
  semantic::SVConcurrentAssertionStatementOp op;
  bool useAutomaton;
  bool automatonTooLarge = false;

  // The statement.
  mlir::Location location;
  mlir::SmallVector<mlir::Operation *> children;

  void emitEvaluationCoverageHit(mlir::Value enabled = {});

  // The property automaton, and the stub that stands in for the property it
  // executes.
  std::optional<PropertyAutomaton> automaton;
  mlir::Operation *automatonProperty = nullptr;
  mlir::Operation *automatonStub = nullptr;
  std::unique_ptr<mlir::Block> automatonHolder;

  // The statement kind, its reports and the procedural epoch.
  bool proceduralAttempt;
  /// Holds true until the one attempt of an assertion in an initial procedure
  /// begins; null for an assertion that begins one at every tick.
  mlir::Value soleAttemptPending;
  bool proceduralStatement;
  mlir::Value proceduralEpochCurrent;

  // Whether the statement is an expect, and whether this is its monitor.
  bool expect;
  bool expectMonitor;

  // Assertion and action control, disable, clocks, local instances and global
  // future calls.
  bool cover;
  bool coverSequence;
  bool assertion;
  bool observable;
  mlir::IntegerAttr assertionControlID;
  bool attemptControlled;
  bool killControlled;
  bool actionControlled;
  size_t leadingChildCount = 0;
  mlir::Operation *disable = nullptr;
  // The outermost instance owns the monitor's locals. A nested instance's local
  // formals alias the locals of the outer instance that are their actuals.
  semantic::SVAssertionInstanceExpressionOp localInstance;
  mlir::SmallVector<semantic::SVAssertionInstanceExpressionOp>
      nestedLocalInstances;
  bool localMonitor;
  mlir::Operation *property;
  mlir::Operation *clock;
  bool clockEventList = false;
  mlir::SmallVector<semantic::SVCallExpressionOp> globalFutureCalls;

  /// Whether an attempt may begin now that its leading clock ticked, or null if
  /// one always may. `ticked` tells whether it did where other clocks wake the
  /// monitor too. Ask once for each wake.
  mlir::Value queryAttemptEnabled(mlir::Value ticked = {});
  mlir::Value queryAttemptEnabledForCoverage();
  void ensureAttemptEnabled(mlir::Value &enabled);
  mlir::Value gateNewAttempt(mlir::Value candidate, mlir::Value enabled);
  mlir::Value queryActionState();
  mlir::Value gateActionPermission(mlir::Value condition, mlir::Value enabled,
                                   bool reportedPassed, bool vacuous);
  mlir::Value gateActionResult(mlir::Value condition, mlir::Value actionState,
                               bool reportedPassed, bool vacuous);
  mlir::Value makeDisableActor(
      mlir::Operation *disableExpression,
      sim::SimObserverBindOp observerBinding, mlir::Value initialValue,
      mlir::StringRef role, sim::EventRegion home,
      mlir::ArrayRef<mlir::Value> extra,
      llvm::function_ref<void(mlir::OpBuilder &, mlir::Block &)> onTransition);

  // The property: abort, negation, strengths, implication, sequences,
  // persistent forms and match calls.
  semantic::SVAbortAssertionExprOp abort;
  mlir::Operation *abortCondition = nullptr;
  // Distinguish abort(not(P)) from not(abort(P)).  Both retain the same
  // monitor for P, but only the latter negates the result forced by the abort
  // condition itself.
  bool temporalNegationOutsideAbort = false;
  semantic::SVUnaryAssertionExprOp temporalNegation;
  semantic::SVStrongWeakAssertionExprOp endStrength;
  std::optional<bool> explicitConsequentEndStrong;
  mlir::Operation *endStrengthSource;
  bool firstMatch = false;
  bool multiClockAttempt = false;
  MultiClockSequence multiClockSequence;
  semantic::SVBinaryAssertionExprOp implication;
  std::optional<FiniteSequenceWindows> windowSequence;
  FixedSequence sequence;
  FixedSequence antecedentSequence;
  FixedSequenceAlternatives antecedentAlternatives;
  FixedSequenceAlternatives consequentAlternatives;
  FixedSequenceAlternatives sequenceAlternatives;
  PersistentRepetitionSequence persistentRepetition;
  bool hasPersistentRepetition = false;
  FixedSequenceAge persistentAntecedentConsequent;
  bool persistentAntecedentImplication = false;
  PersistentUntilProperty persistentUntil;
  bool hasPersistentUntil = false;
  PersistentUnaryProperty persistentUnary;
  bool hasPersistentUnary = false;
  PersistentDelaySequence persistentDelay;
  bool hasPersistentDelay = false;
  bool nonoverlapped = false;
  bool followedBy = false;
  size_t antecedentAlternativeAdmissionCount = 1;
  size_t consequentAlternativeAdmissionCount = 1;
  std::optional<bool> consequentUniformIntrinsicEndStrong;
  std::optional<bool> expectEndStrong;
  mlir::Operation *sequenceCompletionSource;
  bool branchingSequence;
  bool branchingAntecedent;
  bool branchingConsequent;
  bool expectOneCycleBoolean;
  bool expectBoundedBranching;
  bool deterministicImplicationNeedsEOS;
  bool combinedBoundedBranching;
  bool combinedBooleanBranching;
  size_t antecedentHorizon;
  size_t consequentHorizon;
  std::optional<bool> plainEndStrong;
  struct OutlinedMatchCall {
    sim::SimFuncOp function;
    mlir::SmallVector<mlir::Value> captures;
    mlir::Location location;
  };

  bool usesWeakSequenceCompletion();
  mlir::LogicalResult
  scheduleMatchCalls(mlir::ArrayRef<OutlinedMatchCall> calls, uint64_t node);
  mlir::FailureOr<OutlinedMatchCall>
  outlineSampledMatchCall(semantic::SVCallExpressionOp call, uint64_t node,
                          llvm::function_ref<bool(mlir::StringRef)> isLocal);

  // Monitor state, disable observers and reports.
  mlir::Type stateType;
  mlir::Value zero;
  mlir::Value killEpochStorage;
  bool persistentStateOwner;
  mlir::Value stateStorage;
  mlir::SmallVector<mlir::Value, 3> attemptActionStateStorages;
  mlir::SmallVector<mlir::Value, 4> fixedStateStorages;
  mlir::Value windowLive;
  mlir::SmallVector<mlir::SmallVector<mlir::Value>> windowHistories;
  // The live attempts of each automaton state. Under assertion action control
  // (IEEE 1800-2023 20.11) a counter has three lanes, for the attempts that
  // started while a nonvacuous pass, a vacuous pass and a failure executed
  // their action, so that the code for a state is that of one counter.
  mlir::SmallVector<mlir::Value> automatonCounts, automatonNextCounts;
  mlir::Value automatonPassesAtEnd, automatonFailsAtEnd;
  mlir::Value initialDisable;
  sim::SimObserverBindOp disableObserverBinding;
  struct ReportCallback {
    sim::SimFuncOp function;
    mlir::SmallVector<mlir::Value> captures;
    mlir::Location location;
    /// The action block that the function and each copy of it run, or null for
    /// a default or coverage report.
    mlir::Operation *action = nullptr;
  };
  std::optional<ReportCallback> passReport;
  std::optional<ReportCallback> failReport;
  uint64_t nodeID;

  mlir::Value countNewAttempt(mlir::Value enabled);
  mlir::Value automatonRef();
  mlir::Value automatonCounter();
  /// Choose the layout of the counters. Where no state can repeat, an attempt
  /// ends after a known number of ticks, which bounds a lane, and one word can
  /// hold the counters of all states.
  void planAutomatonCounters();
  /// No run starts so many attempts that a lane of 42 bits overflows.
  unsigned automatonLaneBits = 42;
  bool automatonPacked = false;
  /// The most attempts that one tick can move to each target, if no state can
  /// repeat.
  std::map<int, unsigned> automatonArrivals;
  unsigned automatonWordBits = 128;
  /// Whether each tick steps all states without a branch.
  bool automatonStraight = false;
  mlir::Type getAutomatonCounterType() const;
  /// The attempts in a counter that `outcome` reports.
  mlir::Value getAutomatonLane(mlir::OpBuilder &atBuilder, mlir::Location at,
                               mlir::Value counter, int outcome) const;
  void guardReactiveCallback(sim::SimFuncOp evaluator,
                             mlir::SmallVectorImpl<mlir::Value> &captures,
                             mlir::Location callbackLocation,
                             mlir::StringRef killEpochAttr);
  mlir::SmallVector<mlir::Value> materializeReactiveCallbackCaptures(
      mlir::ArrayRef<mlir::Value> callbackCaptures,
      mlir::Location callbackLocation);
  mlir::LogicalResult
  outlineDisableObserver(mlir::ArrayRef<mlir::Value> stateStorages);
  /// Capture through `capture` what the disable condition reads, for a
  /// coordinator that ends the live attempts at the end of simulation. The
  /// result lists the coordinator's argument of each capture.
  mlir::SmallVector<unsigned>
  captureDisableCondition(llvm::function_ref<unsigned(mlir::Value)> capture);
  /// Return from `coordinator` at once when the current disable condition is
  /// true. The result is the block where its body starts.
  mlir::Block *
  returnWhenDisabled(sim::SimFuncOp coordinator,
                     mlir::ArrayRef<unsigned> disableCaptureIndices);
  mlir::LogicalResult
  cancelDisabledSample(mlir::Block *wait,
                       mlir::ArrayRef<mlir::Value> stateStorages);
  /// A tick of the assertion clock that cancelDisabledSample split: `cancel`
  /// runs when `disable iff` holds, `evaluate` otherwise, and both return to
  /// `wait` for the next tick.
  struct DisabledTick {
    mlir::Block *cancel;
    mlir::Block *evaluate;
    mlir::Block *wait;
  };
  mlir::SmallVector<DisabledTick, 1> disabledTicks;
  mlir::LogicalResult
  cancelKilledSample(mlir::ArrayRef<mlir::Value> stateStorages,
                     mlir::ArrayRef<mlir::Value> queues = {});
  void scheduleReportedResult(bool passed);
  void scheduleResult(bool passed);

  // Result scheduling, persistent attempts and aborts, and end-of-simulation
  // reports.
  struct PersistentAbortPlan {
    mlir::FlatSymbolRefAttr dispatcher;
    mlir::SmallVector<mlir::Value> operands;
  };

  bool shouldScheduleReportedResult(bool passed);
  bool shouldScheduleResult(bool operandPassed);
  void scheduleCount(mlir::Value count, bool passed);
  mlir::Value computePersistentAttemptCount(mlir::Value attemptEnabled,
                                            mlir::Value antecedentTruth,
                                            mlir::Value handoffStorage);
  mlir::LogicalResult
  outlineCountedEndOfSimulation(mlir::ArrayRef<mlir::Value> countStorages,
                                mlir::ArrayRef<mlir::Value> bitsetStorages,
                                bool passed, mlir::StringRef identityTag,
                                mlir::Operation *source);
  mlir::FailureOr<std::optional<PersistentAbortPlan>>
  preparePersistentAbort(mlir::ArrayRef<mlir::Value> countStorages,
                         mlir::ArrayRef<mlir::Value> bitsetStorages);
  mlir::LogicalResult
  abortPersistentSample(mlir::Block *wait,
                        const std::optional<PersistentAbortPlan> &plan,
                        mlir::Value currentAttemptCount);
  std::optional<bool> decidePendingHandoff(bool consequentStrong) const;
  mlir::LogicalResult outlineEndOfSimulationReports(
      mlir::ArrayRef<mlir::Value> liveStateStorages, size_t horizon,
      size_t firstLiveAge, std::optional<bool> operandStrongOverride,
      std::optional<bool> completionPassedOverride = std::nullopt,
      mlir::StringRef identitySuffix = {},
      mlir::ArrayRef<mlir::Value> actionStateStorages = {},
      mlir::Value pendingCount = {});

  // Local variables and match items.
  struct LocalState {
    std::string path;
    mlir::Type type;
    mlir::Operation *initializer = nullptr;
  };
  mlir::SmallVector<LocalState> locals;
  llvm::StringMap<unsigned> localIndices;
  mlir::SmallVector<std::pair<std::string, unsigned>> localAliases;

  mlir::LogicalResult prepareAssertionLocals();

  // Local bindings.
  void bindLocals(mlir::ArrayRef<mlir::Value> localValues);
  mlir::FailureOr<mlir::SmallVector<mlir::Value>> initializeLocals();
  mlir::FailureOr<mlir::SmallVector<mlir::Value>>
  applyMatchItems(mlir::ArrayRef<mlir::Operation *> items,
                  mlir::SmallVector<mlir::Value> localValues);
};

} // namespace talos::simlowering

#endif // TALOS_LIB_CONVERSION_TALOSTOSIMULATION_CONCURRENTASSERTIONLOWERING_H
