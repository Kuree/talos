//===- RandomizeLowering.h - Lowering one randomize() call ------*- C++ -*-===//
//
// The state of lowering one randomize() call and the phases that emit its code.
// LowerUnitRandomize.cpp holds run(), which calls the phases in order; the
// others live in the LowerUnitRandomize*.cpp files.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_LIB_CONVERSION_TALOSTOSIMULATION_RANDOMIZELOWERING_H
#define TALOS_LIB_CONVERSION_TALOSTOSIMULATION_RANDOMIZELOWERING_H

#include "LowerUnit.h"
#include "RandomArithmetic.h"

#include "talos/Solver/ConstraintSolver.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/MapVector.h"

#include <optional>

namespace talos::simlowering {

/// The lowering of one randomize() call, over the UnitLowering that emits the
/// code. lowerRandomize makes one per call and runs it once; lowering an
/// element plan recurses into lowerRandomize, so the state of one call cannot
/// live in UnitLowering itself.
class RandomizeLowering {
public:
  using CapturedLValue = UnitLowering::CapturedLValue;
  using RandomElementBindings = UnitLowering::RandomElementBindings;

  RandomizeLowering(UnitLowering &unit, semantic::SVCallExpressionOp op,
                    mlir::Value receiverOverride,
                    const RandomElementBindings *elementBindings)
      : unit(unit), builder(unit.builder), function(unit.function),
        current(unit.current), values(unit.values), lvalues(unit.lvalues),
        thisObject(unit.thisObject),
        enclosingThisObject(unit.enclosingThisObject),
        randomizeCandidateValues(unit.randomizeCandidateValues),
        expressionCaptures(unit.expressionCaptures),
        lvalueExpressionCaptures(unit.lvalueExpressionCaptures), op(op),
        receiverOverride(receiverOverride), elementBindings(elementBindings),
        location(getSemanticLocation(op)) {}

  mlir::FailureOr<mlir::Value> run();

private:
  // The phases of run(), in the order it calls them.

  // Separates the element plans from the call's children and finds the receiver
  // of a shared helper.
  mlir::LogicalResult prepareCall();
  // A call dispatched on a nested random object.
  mlir::FailureOr<mlir::Value> lowerNestedDispatch();
  // A call dispatched on the receiver's class.
  mlir::FailureOr<mlir::Value> lowerDispatch();
  // One alternative of a dispatched call. Adds its proof to `proof`, or takes
  // that away if the alternative can succeed.
  mlir::FailureOr<mlir::Value>
  lowerAlternative(semantic::SVCallExpressionOp alternative,
                   mlir::Value loweredReceiver, mlir::Type resultType,
                   UnitLowering::RandomUnsatProof &proof);
  // The call returns 0 in every mode if the plans of `helpers` do.
  void reportUnsatisfiable(mlir::SmallVector<mlir::StringAttr, 2> helpers);
  // Moves the blocks from `plan` to the end of the function, which compute
  // `result`, into a function of their own and calls it at the end of `caller`.
  mlir::FailureOr<mlir::Value>
  outlinePlan(mlir::Block *caller, mlir::Block *plan, mlir::Value result);
  // The call's metadata, receiver and constraint template.
  mlir::LogicalResult readCallMetadata();
  // Randomize hooks and the planned random properties.
  mlir::LogicalResult planProperties();
  // Nested random objects: their hooks, and the constraints of null ones.
  mlir::LogicalResult planNestedObjects();
  // Stops the simulation if a pre_randomize() of a contained object has changed
  // the class of an object that a dispatch selected this plan for.
  mlir::LogicalResult checkNestedSelections();
  // Constraint modes and runtime element plans.
  mlir::LogicalResult planElements();
  // Random streams and property domains.
  mlir::LogicalResult planPropertyDomains();
  // randc plans, alias equalities, solve-before edges and priorities.
  mlir::LogicalResult planOrdering();
  // The program instructions and the arithmetic graph.
  void initializeProgram();
  // The fallback program, guard prefixes and safe constraint values.
  mlir::LogicalResult prepareGuards();
  // Priority contexts, soft constraints and dist weights.
  mlir::LogicalResult emitConstraintProgram();
  // The serialized program.
  mlir::LogicalResult serializeProgram();
  // The constraint blocks that are enabled in every mode.
  uint64_t getFixedConstraintModes();
  // Proposal tables, domains and definitions.
  mlir::LogicalResult planProposals();
  // The sampler.
  void emitSampler();
  // Whether every field with a domain that has a bit in `active` holds a value
  // of the domain in `assignment`.
  mlir::Value createDomainCheck(mlir::Value assignment, mlir::Value active,
                                llvm::ArrayRef<bool> fixed = {});
  // `provenFailure`, for constraints that the analysis finds unsatisfiable.
  mlir::Value createProvenFailure();
  // The constraint check, native stages, retries and writeback; returns the
  // result of randomize().
  mlir::FailureOr<mlir::Value> emitStagesAndWriteback();

  UnitLowering &unit;
  // The UnitLowering state the lowering reads and writes, by its own names.
  mlir::OpBuilder &builder;
  sim::SimFuncOp &function;
  mlir::Block *&current;
  llvm::StringMap<mlir::Value> &values;
  llvm::StringMap<mlir::Value> &lvalues;
  mlir::Value &thisObject;
  mlir::Value &enclosingThisObject;
  mlir::SmallVector<mlir::Value> &randomizeCandidateValues;
  llvm::DenseMap<mlir::Operation *, mlir::Value> &expressionCaptures;
  llvm::DenseMap<mlir::Operation *, mlir::Value> &lvalueExpressionCaptures;
  // The call being lowered.
  semantic::SVCallExpressionOp op;
  mlir::Value receiverOverride;
  const RandomElementBindings *elementBindings;

  // The call: its location, receiver, metadata and constraint template.
  mlir::Location location;
  mlir::SmallVector<mlir::Operation *> children;
  mlir::SmallVector<semantic::SVCallExpressionOp> elementPlans;
  mlir::ArrayAttr properties;
  mlir::ArrayAttr containerProperties;
  mlir::ArrayAttr nestedConstraintModes;
  mlir::ArrayAttr nestedHooks;
  mlir::ArrayAttr recursiveAliasGuards;
  mlir::DenseI64ArrayAttr staticConstraintStorages;
  bool scopeRandomize;
  unsigned receiverIndex;
  uint64_t totalWidth;
  uint64_t constraintCount;
  bool checkerOnly;
  mlir::Value receiver;
  sim::ClassHandleType objectType;
  sim::SimRandomConstraintTemplateOp constraintTemplate;

  bool isReceiverChild(size_t index);
  mlir::FailureOr<mlir::Value>
  lowerSharedHelper(semantic::SVCallExpressionOp alternative,
                    mlir::Value loweredReceiver, mlir::Type resultType);

  // Randomize hooks and the planned random properties.
  struct DomainPattern {
    mlir::APInt mask;
    mlir::APInt value;
    mlir::APInt freeMask;
    uint64_t cardinality;
  };
  struct PropertyDomain {
    uint32_t offset;
    unsigned width;
    mlir::SmallVector<DomainPattern> patterns;
    uint64_t cardinality;
  };
  struct ObjectPathElement {
    RandomObjectSlot slot;
    mlir::Type concreteType;
    mlir::Type storageType;
    unsigned modeIndex;
    mlir::FlatSymbolRefAttr modeField;
  };
  struct Property {
    mlir::FlatSymbolRefAttr field;
    mlir::Type type;
    unsigned width;
    unsigned modeIndex;
    bool isContainerSize;
    mlir::Type containerType;
    uint64_t sizeConstraintMask;
    bool hasUnconditionalSizeConstraint;
    mlir::Value nestedObjectReference;
    mlir::Type nestedObjectType;
    mlir::FlatSymbolRefAttr nestedField;
    unsigned nestedModeIndex;
    mlir::FlatSymbolRefAttr nestedModeField;
    bool isSigned;
    mlir::Value reference;
    bool isRandC;
    mlir::Value randcKeyReference;
    mlir::Value randcPositionReference;
    mlir::Value nextRandcKey;
    mlir::Value nextRandcPosition;
    std::optional<uint64_t> randomModeStorage;
    mlir::SmallVector<PropertyDomain> domains;
    mlir::SmallVector<ObjectPathElement> nestedObjectPath;
    RandomObjectSlot nestedObjectSlot;
    mlir::Value nestedObjectID;
    mlir::Value nestedAbsent{}, nestedEnabled{};
    mlir::Type nestedStorageType{};
    mlir::Value elementModeReference{};
    mlir::FlatSymbolRefAttr nestedElementModeField{};
    unsigned elementWidth = 0;
    mlir::Value disabledElements{};
    mlir::Value originalScalar{};
    mlir::Value currentValue{};
    mlir::DenseI64ArrayAttr storagePath{};
    mlir::Type storageType{};
    uint64_t parentModeMask = 0;
    uint64_t staticModeMask = UINT64_MAX;
    mlir::Value randcDomainReference{};
    mlir::Value nextRandcDomain{};
    /// A fixed shadow of the leading elements of the container whose size
    /// is the property at `sizePropertyIndex`.
    bool isContainerElements = false;
    unsigned sizePropertyIndex = 0;
  };
  mlir::SmallVector<Property, 0> planned;
  // Root handle and null test shared by the constraint and field snapshots.
  llvm::DenseMap<std::pair<mlir::Attribute, mlir::Attribute>,
                 std::pair<mlir::Value, mlir::Value>>
      nestedRoots;
  mlir::FailureOr<std::pair<mlir::Value, mlir::Value>>
  loadNestedRoot(RandomObjectSlot slot, mlir::Type storage);
  mlir::Type i64;
  bool hasRealProperties;
  struct ContainerProperty {
    mlir::Type type;
    mlir::Type elementType;
    unsigned elementWidth;
    unsigned modeIndex;
    mlir::Value reference;
    mlir::Value nestedObjectReference;
    mlir::Type nestedObjectType;
    mlir::FlatSymbolRefAttr nestedField;
    unsigned nestedModeIndex;
    mlir::FlatSymbolRefAttr nestedModeField;
    mlir::SmallVector<ObjectPathElement> nestedObjectPath;
    bool inertClassHandles;
    RandomObjectSlot nestedObjectSlot;
    std::optional<unsigned> memberSizeProperty = std::nullopt;
  };
  mlir::SmallVector<ContainerProperty> plannedContainers;
  mlir::SmallVector<bool> containerNeedsIdentity;
  bool hasRandC;
  bool hasRuntimeForeachConstraint = false;
  bool useCyclicPlan = false;
  mlir::Value stateReference;
  mlir::Value randomContext;
  mlir::Value state;
  mlir::Value increment;
  mlir::Value mode;
  /// Null if the call has no receiver with modes of its own.
  mlir::Value modeReference;
  mlir::Value constraintMode;

  mlir::LogicalResult callHook(sim::RandomizeHookAttr hook, mlir::Value object);
  CapturedLValue captureProperty(const Property &property);
  mlir::FailureOr<mlir::Value> loadProperty(const Property &property);
  mlir::FailureOr<mlir::Value> loadContainerProperty(const Property &property);
  mlir::LogicalResult storeProperty(const Property &property,
                                    mlir::Value value);
  mlir::LogicalResult
  parseNestedObjectPath(mlir::ArrayAttr pathAttr,
                        mlir::SmallVectorImpl<ObjectPathElement> &path);
  static mlir::Type containerOwnerType(const ContainerProperty &property);

  // Nested random objects: their hooks, and the constraints of null ones.
  struct NestedHookRuntime {
    /// An object on the way to `object`, and its mode for the next link.
    struct Link {
      mlir::Value owner;
      mlir::FlatSymbolRefAttr modeField;
      unsigned modeIndex;
    };
    sim::RandomizeHookAttr hook;
    mlir::Value object, objectID;
    /// Whether no handle on the way is null.
    mlir::Value present;
    /// The mode of the first handle in the receiver.
    unsigned modeIndex;
    mlir::SmallVector<Link> links;
    mlir::Value called;
  };
  /// The objects with a post_randomize() hook that take part in the solve.
  mlir::SmallVector<NestedHookRuntime> nestedHookRuntimes;
  mlir::FailureOr<NestedHookRuntime>
  findHookObject(sim::RandomNestedHooksAttr hooks, bool beforeSolve);
  mlir::FlatSymbolRefAttr findModeField(mlir::Type objectType);
  /// Call the hook if the object is enabled now and none of `visited` had the
  /// call. Sets runtime.called.
  mlir::LogicalResult callNestedHook(sim::RandomizeHookAttr hook,
                                     NestedHookRuntime &runtime,
                                     mlir::ArrayRef<NestedHookRuntime> visited);
  mlir::Value nullNestedConstraintMask;

  mlir::Value loadRandomState();
  void storeRandomState(mlir::Value nextState);
  mlir::Value constant64(uint64_t value);
  mlir::Value constantLike(mlir::Value exemplar, uint64_t value);

  // Constraint modes and runtime element plans.
  unsigned assignmentWidth;
  mlir::IntegerType assignmentType;
  mlir::APInt domainMask;
  mlir::Value domainMaskConstant;
  mlir::Value relevantMode;
  mlir::Value randomizationEnabled;
  /// Whether an exact proposal is a solution: each nested field that it depends
  /// on is active or has no object.
  mlir::Value proposalInputsEnabled;
  /// Whether all these fields are active, as one comparison of the mode masks.
  /// Null if the separate flags are as good. If set, the paths that end the
  /// planned sampling store plannedState.
  mlir::Value proposalInputsActive;
  /// The state of the generator after the planned sampling.
  mlir::Value plannedState;
  mlir::Value areProposalInputsAvailable();
  mlir::APInt proposalInputs;
  mlir::Value allPropertiesDisabled;
  mlir::Value relevantConstraintMode;
  mlir::Value allConstraintsEnabled;
  struct RuntimeElementWriteback {
    mlir::Value original;
    mlir::Value staged;
    mlir::Value count;
    mlir::Value enabled;
    sim::RandomClassElementPlanAttr classElement;
    mlir::Value containerReference;
    mlir::Value resized;
  };
  mlir::SmallVector<RuntimeElementWriteback> elementWritebacks;
  mlir::Block *elementFailure;
  mlir::SmallVector<std::pair<semantic::SVCallExpressionOp, unsigned>>
      resizedPlans;
  llvm::SmallDenseSet<unsigned> stagedSizeProperties;

  mlir::Value constantAssignment(const mlir::APInt &value);
  mlir::Value constantAssignment64(uint64_t value);
  mlir::LogicalResult forEachRuntimeIndex(
      mlir::Value count,
      mlir::function_ref<mlir::LogicalResult(mlir::Value)> visit);
  mlir::LogicalResult forEachRuntimeElement(
      mlir::Value container, mlir::Value count,
      mlir::function_ref<mlir::LogicalResult(mlir::Value)> visit);
  mlir::Value readRuntimeElement(mlir::Type type, mlir::Value container,
                                 mlir::Value key);
  void writeRuntimeElement(mlir::Value container, mlir::Value key,
                           mlir::Value element);
  mlir::Value elementFieldReference(mlir::Value object, mlir::Type elementType,
                                    mlir::FlatSymbolRefAttr field);
  /// The field with the rand_mode() bits of the variables of a class.
  mlir::FlatSymbolRefAttr classModeField(sim::ClassHandleType handle);
  mlir::FlatSymbolRefAttr classConstraintModeField(sim::ClassHandleType handle);
  mlir::LogicalResult stageElements(semantic::SVCallExpressionOp plan,
                                    mlir::Value solvedSize);

  // Random streams and property domains.
  mlir::Value zeroAssignment;
  mlir::Value currentAssignment;
  mlir::Value mutableMask;
  mlir::SmallVector<mlir::Value> propertyEnabled;
  mlir::SmallVector<mlir::Value> propertyMutableMasks;
  struct RealPropertyLeaf {
    unsigned property, offset, width;
    mlir::FloatType type;
    mlir::Value current, enabled;
  };
  mlir::SmallVector<RealPropertyLeaf> realPropertyLeaves;
  llvm::DenseMap<unsigned, unsigned> realPropertyOffsets;
  bool hasArrayElementModes;
  mlir::SmallVector<uint32_t> propertyOffsets;

  mlir::Value next32(mlir::Value &streamState);
  mlir::Value next64(mlir::Value &streamState);
  mlir::Value nextAssignment(mlir::Value &streamState);
  /// The first assignment to try: the kept values and a draw for the others.
  /// Sets `draw` to the whole draw.
  mlir::Value drawStart(mlir::Value &streamState, mlir::Value &draw);
  /// The first assignment for the search with modes. If proposalInputsActive is
  /// set, it is computed where the search begins, because the usual call then
  /// only moves the generator on.
  mlir::Value getModeStart();
  /// For a branch to the successful path. The search for a solution that the
  /// other side may do is long, and would else count as the busy part.
  static constexpr int32_t likelyWeights[] = {1 << 10, 1};
  static unsigned countBits(uint64_t bits);
  uint64_t propertyDomainMask(const Property &property);
  uint64_t propertyDomainCardinality(const Property &property);
  static uint64_t expandConstantBits(uint64_t index, uint64_t outputMask);
  uint64_t materializeConstantPropertyDomainIndex(const Property &property,
                                                  uint64_t index);
  mlir::Value expandStaticBits(mlir::Value index, uint64_t outputMask);
  mlir::Value materializePropertyDomainIndex(const Property &property,
                                             mlir::Value index);
  mlir::FailureOr<mlir::Value> toRandomScalar(mlir::Value value,
                                              mlir::Location valueLocation);
  mlir::BlockArgument forEachLeadingElement(
      const Property &property, mlir::Value container, mlir::Value initial,
      mlir::function_ref<mlir::Value(mlir::Value ordinal, mlir::Value carried)>
          visit);
  void storeContainerElements(const Property &property, mlir::Value container,
                              mlir::Value elements);

  // randc plans, alias equalities, solve-before edges and priorities.
  struct CyclicField {
    unsigned width, offset;
    mlir::Value enabled, key, position, domain, mask{};
  };
  mlir::SmallVector<CyclicField> cyclicFields;
  mlir::SmallVector<std::pair<unsigned, unsigned>> cyclicFieldRanges;
  mlir::Value activeGuardBits;
  struct AliasEquality {
    uint32_t leftOffset;
    uint32_t rightOffset;
    unsigned width;
    mlir::Value active;
    mlir::Value sameObject;
    unsigned leftProperty;
    unsigned rightProperty;
  };
  mlir::SmallVector<AliasEquality> aliasEqualities;
  mlir::Value fixedAssignment;
  bool hasSoftConstraint = false;
  struct SolveBeforeEdge {
    mlir::APInt beforeMask;
    mlir::APInt afterMask;
    uint32_t constraintBlock;
    bool functionPriority = false;
    mlir::Operation *source = nullptr;
    uint32_t origin = 0;
    unsigned beforePath = UINT_MAX, afterPath = UINT_MAX;
    bool projectArguments = false;

    bool operator==(const SolveBeforeEdge &other) const {
      return beforeMask == other.beforeMask && afterMask == other.afterMask &&
             constraintBlock == other.constraintBlock &&
             functionPriority == other.functionPriority &&
             source == other.source && beforePath == other.beforePath &&
             afterPath == other.afterPath &&
             projectArguments == other.projectArguments;
    }
  };
  mlir::SmallVector<mlir::APInt> propertyMasks;
  mlir::SmallVector<SolveBeforeEdge> solveBeforeEdges;
  mlir::SmallVector<mlir::APInt> solveBeforeLayerMasks;
  bool hasSolveBefore = false;
  bool hasFunctionPriority = false;
  struct PriorityPath {
    mlir::APInt mask;
    bool argument;
    unsigned context;
    bool local = true;
    unsigned call = 0;
  };
  struct PriorityContext {
    unsigned parent;
    mlir::Operation *condition;
    bool positive;
    std::optional<int64_t> index = std::nullopt;
  };
  mlir::SmallVector<PriorityContext> priorityContexts;
  llvm::DenseMap<mlir::Operation *, mlir::SmallVector<PriorityPath>>
      priorityPaths;
  // Whether block modes or constraint guards can remove a declared cycle.
  // The runtime solver then orders only the surviving edges.
  bool modeDependentSolveCycle = false;
  bool hasNativeFunctionStages = false;
  mlir::Block *nativeCaptureEntry = nullptr;

  bool hasConditionalPaths(const SolveBeforeEdge &edge);

  // Native candidates, program instructions, dependencies and templates.
  mlir::Block *nativeDispatch = nullptr;
  mlir::Block *nativeSample = nullptr;
  mlir::Value nativeCandidate, nativeRemaining, nativeState, nativeInitialState;
  struct NativeResultCache {
    mlir::Value value, ready;
  };
  llvm::DenseMap<mlir::Operation *, NativeResultCache> nativeResultCaches;
  struct EncodedInstruction {
    uint8_t opcode;
    uint32_t width;
    uint8_t flags = 0;
    uint32_t operand = 0;
    uint64_t immediate = 0;
    std::optional<mlir::APInt> literal;
  };
  mlir::SmallVector<EncodedInstruction> programInstructions;
  mlir::SmallVector<mlir::Value> programCaptures;
  llvm::DenseMap<mlir::Operation *, uint32_t> programExpressionCaptures;
  /// What each captured predicate over state means, as constraints over the
  /// state that it reads. Only the proof that a call never succeeds uses them:
  /// the program of the call keeps one bit for each predicate.
  struct StateDefinitions {
    /// Set in the operand of a capture that numbers an entry of `states`.
    static constexpr uint32_t stateFlag = uint32_t{1} << 31;
    mlir::SmallVector<EncodedInstruction> instructions;
    llvm::DenseMap<mlir::Operation *, uint32_t> temporaries;
    uint64_t temporaryCount = 0;
    llvm::MapVector<mlir::Operation *, uint32_t> states;
    llvm::DenseSet<uint32_t> captures;
    size_t reads = 0;
  } stateDefinitions;
  /// Set while a definition is emitted.
  bool definesState = false;
  llvm::DenseMap<unsigned, std::pair<uint32_t, uint32_t>> realPropertyCaptures;
  bool hasRealProgram;
  bool hasSequenceQueries = false;
  struct ExpressionDependencies {
    bool candidate;
    bool runtimeInput;
  };
  RandomArithmetic *arithmeticGraph = nullptr;
  llvm::DenseMap<mlir::Operation *, ExpressionDependencies>
      expressionDependencies;
#ifdef TALOS_ENABLE_Z3
  static constexpr bool rawDistWeights = true;
#else
  static constexpr bool rawDistWeights = false;
#endif
  mlir::Operation *activeSoftDistSource = nullptr;
  struct DistRangePlan {
    uint64_t lower;
    uint64_t cardinality;
    uint64_t coefficient;
    uint64_t selectionCoefficient;
    uint32_t weightCapture;
    bool weightSigned;
    mlir::Value weight;
    uint64_t itemIdentity;
    bool perRange;
    uint32_t intervalFlags = 0;
    mlir::Value capturedLower{};
    mlir::Value capturedUpper{};
  };
  // IEEE 1800-2023 18.5.3 distributes the value of any integral expression
  // that contains a rand variable. A rand property or a constant selection of
  // one is an assignment field; any other expression is exported to the
  // sampling plan bit by bit.
  struct DistTarget {
    // The distributed expression without its context conversion.
    mlir::Operation *value = nullptr;
    // The planned property when the value is one complete rand property.
    std::optional<unsigned> property;
    // Exported bit by bit rather than read from the assignment field at
    // `offset`.
    bool exported = false;
    uint32_t offset = 0;
    unsigned width = 0;
    bool isSigned = false;
  };
  struct DistPlan {
    mlir::Operation *source;
    DistTarget target;
    uint32_t constraintBlock;
    mlir::SmallVector<DistRangePlan> ranges;
    mlir::Operation *softSource;
  };
  mlir::SmallVector<DistPlan> distPlans;
  llvm::DenseSet<mlir::Operation *> emptyDistributions;
  struct DistIntervalExpression {
    mlir::Operation *first;
    mlir::Operation *last;
    unsigned comparisonWidth;
    unsigned targetWidth;
    bool isSigned;
  };
  struct DistBoundExpression {
    DistIntervalExpression interval;
    bool upper;
  };
  struct DistMassExpression {
    DistIntervalExpression interval;
    uint32_t weightCapture;
  };
  llvm::DenseMap<uint32_t, DistBoundExpression> expressionBounds;
  llvm::DenseMap<uint32_t, DistMassExpression> expressionMasses;
  // Expression weights share immutable program temporaries and export one
  // Boolean root per bit. The dummy capture retains their existing ABI width.
  mlir::SmallVector<mlir::Operation *> expressionWeightSources;
  mlir::SmallVector<std::optional<uint32_t>> expressionWeightSlots;
  mlir::SmallVector<std::optional<uint32_t>> expressionWeightScales;
  uint32_t activeProgramConstraintBlock;
  llvm::DenseMap<mlir::Value, bool> templateVariableDependencies;
  llvm::DenseMap<mlir::Value, mlir::Value> materializedTemplateValues;
  llvm::DenseMap<mlir::Value, uint32_t> materializedTemplateCaptures;
  uint64_t programTemporaryCount = 0;
  llvm::DenseMap<mlir::Value, uint32_t> emittedTemplateValues;

  mlir::FailureOr<mlir::SmallVector<mlir::Value>>
  materializeCandidates(mlir::Value assignment, bool preserveSymbols = false);
  void instruction(uint8_t opcode, unsigned width, bool isSigned = false,
                   uint32_t operand = 0, uint64_t immediate = 0);
  void literalInstruction(unsigned width, bool isSigned,
                          const mlir::APInt &value);
  mlir::FailureOr<unsigned> expressionWidth(mlir::Operation *expression);
  ExpressionDependencies dependenciesForExpression(mlir::Operation *expression);
  bool dependsOnCandidate(mlir::Operation *expression);
  bool hasExpressionWeight(size_t capture);
  void emitLiteral(bool value);
  mlir::FailureOr<mlir::Value>
  sliceTemplateValue(mlir::Value value, uint64_t low, uint64_t width,
                     mlir::Location captureLocation);
  mlir::FailureOr<uint32_t>
  appendTemplateCapture(mlir::Value value, uint64_t low, uint64_t width,
                        mlir::Location captureLocation);
  mlir::FailureOr<sim::RandomValueReferenceAttr>
  lookupTemplateReference(sim::SimRandomConstraintValueOp valueOp);
  mlir::FailureOr<std::optional<uint32_t>>
  templateVariableOffset(sim::RandomValueReferenceAttr reference,
                         mlir::Location referenceLocation);
  mlir::FailureOr<mlir::Value>
  materializeTemplateReference(sim::SimRandomConstraintValueOp valueOp,
                               sim::RandomValueReferenceAttr reference);
  mlir::FailureOr<bool> templateDependsOnVariable(mlir::Value value);
  mlir::FailureOr<mlir::Value> materializeTemplateValue(mlir::Value value);
  mlir::LogicalResult
  emitTemplateReference(sim::SimRandomConstraintValueOp valueOp);
  mlir::LogicalResult emitTemplateNode(mlir::Value value);
  mlir::LogicalResult emitTemplateValue(mlir::Value value);

  // The arithmetic graph and program emission.
  mlir::SmallVector<uint64_t> arithmeticPropertyWidths;
  std::optional<RandomArithmetic> arithmetic;
  bool arithmeticFailure = false;
  /// The value and the error of an expression before the solver chooses (IEEE
  /// 1800-2023 18.5.12).
  struct SafeConstraintValue {
    mlir::Value value;
    /// Whether it has no error: no operand is x or z (18.3), every read that it
    /// needs is possible, and no divisor of the state is zero. Operators pass
    /// an error on by the truth tables of 18.5.12.
    mlir::Value valid;
    /// Whether it depends on a variable that the call still chooses.
    mlir::Value random;
    mlir::Value inputs;
    mlir::Value arguments;
    /// Whether it can be evaluated: every read that it needs is possible.
    mlir::Value errors;
    // A state-selected arm or element has a live dependency mask rather than
    // the union of every syntactically referenced random property bit.
    bool dynamicInputs = false;
    // The expression that a kept state value was read for.
    mlir::Operation *reader = nullptr;
    /// Whether an error is an x or z that is read, and nothing else. Null if
    /// that is `errors`.
    mlir::Value defined = {};
    /// `valid` leaves out x and z bits of an array or a structure, which most
    /// expressions only select from. operandValid tests them.
    bool untested = false;
    mlir::Value isDefined() const { return defined ? defined : errors; }
  };
  llvm::DenseMap<mlir::Operation *, uint32_t> emittedArithmeticValues;
  mlir::Operation *priorityHardTarget = nullptr;

  // Foreach constraints over arrays that the call does not change. The
  // generated code writes the state that a body reads into one row for each
  // element, and the solver takes the body once for each row.
  struct RowLoop {
    // The foreach whose body the row is for. The program also holds the guards
    // on the way to it from the outermost foreach.
    mlir::Operation *target = nullptr;
    bool inBody = false;
    // The loops around the body and the number of the iteration in each.
    mlir::SmallVector<std::pair<mlir::Operation *, mlir::Value>> iterations;
    // The queue of the outermost loop, in front of all of them.
    mlir::Value outermostRows;
    mlir::SmallVector<mlir::Value> words;
    llvm::DenseMap<mlir::Operation *, uint32_t> captures;
  };
  std::optional<RowLoop> activeRowLoop;

  mlir::FailureOr<mlir::Value> createRowQueue();
  mlir::LogicalResult emitSequenceMatch(mlir::Operation *value,
                                        mlir::Operation *unknown,
                                        mlir::Operation *sequence,
                                        bool signExtend, bool possible);
  bool canEncodeRowExpression(mlir::Operation *expression);
  bool canEncodeRowConstraint(mlir::Operation *constraint);
  bool readsSoftSize(mlir::Operation *expression);
  bool canEncodeForeachRows();
  mlir::LogicalResult captureRowValue(mlir::Value value, unsigned width,
                                      bool isSigned, uint32_t &word);
  void pushRow(mlir::Value rows);
  mlir::LogicalResult
  withIterator(semantic::SVForeachConstraintOp loop, mlir::Value collection,
               mlir::Value index,
               llvm::function_ref<mlir::LogicalResult()> body);
  mlir::LogicalResult emitForeachRows(mlir::Operation *root);
  mlir::LogicalResult emitForeachRows(mlir::Operation *root,
                                      mlir::Operation *target);
  mlir::LogicalResult
  emitForeachRows(mlir::Operation *root, mlir::Operation *target,
                  llvm::function_ref<mlir::LogicalResult()> emitBody);
  mlir::LogicalResult
  emitForeachSoftRows(mlir::Operation *root,
                      semantic::SVExpressionConstraintOp soft, uint32_t block,
                      llvm::function_ref<mlir::LogicalResult()> emitDisablers);
  mlir::LogicalResult
  emitForeachConstraint(semantic::SVForeachConstraintOp loop,
                        mlir::Operation *softTarget);

  mlir::FailureOr<std::optional<unsigned>>
  arithmeticBinding(mlir::Operation *expression);
  mlir::Operation *arithmeticValidity(mlir::Operation *expression);
  mlir::FailureOr<SafeConstraintValue>
  safeConstraintValue(mlir::Operation *expression);
  /// Whether no bit of `value`, or of an element of it, is x or z.
  mlir::FailureOr<mlir::Value> isKnown(mlir::Value value);
  /// Whether `expression` is state that the check before the solve has tested
  /// for x and z bits. A candidate cannot change them.
  bool isStateTested(mlir::Operation *expression);
  /// Whether `operand` has no error as an operand of a constraint.
  mlir::FailureOr<mlir::Value> operandValid(SafeConstraintValue operand);
  /// Whether the guards of the constraint that `expression` is in include it
  /// (IEEE 1800-2023 18.5.12).
  mlir::FailureOr<mlir::Value> readIsIncluded(mlir::Operation *expression);
  /// Whether the value read for `reader` also reports the missing associative
  /// array entries that `expression`, which is the same, has to report.
  bool reportsSameReads(mlir::Operation *reader, mlir::Operation *expression);
  /// The object among the `random_object_index` of an expression that its
  /// handle names. The position is zero if it is none of them.
  struct RandomObjectPosition {
    mlir::Value position, found;
    SafeConstraintValue handle;
  };
  mlir::FailureOr<RandomObjectPosition>
  randomObjectPosition(mlir::Operation *expression);
  /// Evaluate a `random_object_read` by one read at the position of the object.
  /// Returns no value if the variables of the objects do not allow it.
  mlir::FailureOr<std::optional<SafeConstraintValue>>
  readRandomObject(mlir::Operation *expression, mlir::Type resultType);
  /// Evaluate an index of `queue` that may name its last element with `$`.
  mlir::FailureOr<SafeConstraintValue>
  safeQueueIndexValue(mlir::Operation *index, mlir::Value queue);
  /// Whether `constraint` has no error that is there before the solver
  /// chooses. Adds the places that can read an x or z to symbolErrors.
  mlir::FailureOr<mlir::Value>
  constraintCreationValid(mlir::Operation *constraint);
  /// The variable of a loop over one dimension of an array whose size only the
  /// run knows, or null for every other loop.
  static mlir::DictionaryAttr
  getRuntimeIterator(semantic::SVForeachConstraintOp loop);
  mlir::FailureOr<mlir::Value>
  foreachCreationValid(semantic::SVForeachConstraintOp constraint);
  /// A place in the constraints that fails if it reads an x or z.
  struct SymbolError {
    mlir::Location source;
    uint32_t block;
    /// The guards around it, each with the value that includes it.
    mlir::SmallVector<std::pair<SafeConstraintValue, bool>> guards;
    /// As in SafeConstraintValue.
    mlir::Value defined, valid;
  };
  mlir::SmallVector<SymbolError> symbolErrors;
  /// The guards and the block of the constraint that constraintCreationValid
  /// is at.
  mlir::SmallVector<std::pair<SafeConstraintValue, bool>> creationGuards;
  uint32_t creationBlock = 0;
  /// Set for reads that another evaluation of the same expression reports.
  bool quietReads = false;
  mlir::FailureOr<mlir::Value> symbolFailure(const SymbolError &error);
  /// Whether constraint_mode() leaves `block` on.
  mlir::Value isBlockEnabled(uint32_t block);
  /// Continues where `valid`, and reports symbolErrors on another path.
  mlir::LogicalResult reportSymbolErrors(mlir::Value valid);
  /// The identities of the objects in random containers of this object.
  llvm::DenseMap<sim::RandomClassElementPlanAttr, mlir::Value> containerObjects;
  mlir::LogicalResult
  collectContainerObjects(sim::RandomClassElementPlanAttr container);
  /// Whether `member` reads a variable that this call randomizes in an object
  /// of a random container.
  mlir::FailureOr<mlir::Value> namesContainerObject(mlir::Operation *member);
  /// Evaluate only reads not excluded by a constraint guard (18.5.12).
  mlir::FailureOr<mlir::Value> activeConstraintRead(
      mlir::Operation *constraint,
      llvm::function_ref<bool(mlir::Operation *)> matches,
      llvm::function_ref<mlir::FailureOr<mlir::Value>(mlir::Operation *)>
          check);
  mlir::LogicalResult rejectInvalidReads(mlir::Operation *constraint,
                                         uint32_t block);
  mlir::LogicalResult emitProgramExpression(mlir::Operation *expression);
  /// Whether `expression` compares or joins integral state values, so that a
  /// definition can state it in terms of them.
  bool isStatePredicate(mlir::Operation *expression);
  mlir::LogicalResult defineStatePredicate(mlir::Operation *expression,
                                           uint32_t capture);
  /// The definitions as a random program, or nothing if no two predicates read
  /// the same state.
  mlir::SmallVector<uint8_t> serializeStateDefinitions();
  mlir::LogicalResult emitProgramNode(mlir::Operation *expression);
  mlir::LogicalResult
  emitOrderedEndpoint(mlir::Operation *endpoint,
                      const DistIntervalExpression &interval);
  mlir::APInt domainBound(const DistIntervalExpression &interval, bool upper);
  mlir::LogicalResult emitClippedBound(const DistIntervalExpression &interval,
                                       bool upper);
  mlir::LogicalResult emitBoundValue(uint32_t capture);
  mlir::LogicalResult emitWeightValue(uint32_t capture, mlir::Value value);
  mlir::LogicalResult emitProgramConstraint(mlir::Operation *constraint,
                                            mlir::Operation *softTarget);

  // The program bindings run() restores.
  mlir::Value programSavedThis;

  // The fallback program, guard prefixes and safe constraint values.
  bool emittedHard = false;
  bool emittedSoft = false;
  llvm::DenseMap<mlir::Operation *, uint64_t> softPriorities;
  // Visit constraints in their declared priority order (IEEE 1800-2023
  // 18.5.13.1–2, lrm-2023.txt:35827–35830,35930–35933) so capture slots
  // are independent of operation addresses.
  mlir::SmallVector<std::pair<mlir::Operation *, uint64_t>>
      softDeclarationOrder;
  struct SoftDisable {
    mlir::Operation *source;
    uint64_t declarationOrder;
    uint32_t block;
    mlir::SmallVector<std::pair<mlir::Operation *, bool>> guards;
  };
  mlir::SmallVector<SoftDisable> softDisables;
  struct PriorityInputRecord {
    uint32_t index;
    mlir::APInt references, arguments;
    uint32_t maskCapture = 0;
  };
  mlir::SmallVector<PriorityInputRecord> priorityInputRecords;
  llvm::DenseMap<mlir::Operation *, uint32_t> prioritySourceInstructions;
  // Summarize immutable subtrees once. Safe captures and plane projections
  // request these inventories at every node; walking each complete subtree
  // again would make a nested constraint quadratic in its lowered size.
  llvm::DenseMap<mlir::Operation *, mlir::APInt> referenceInventories;
  llvm::DenseMap<mlir::Operation *, mlir::APInt> argumentInventories;
  llvm::DenseMap<mlir::Operation *, SafeConstraintValue> safeStateValues;
  /// The expressions for the random objects that handles are compared with.
  llvm::DenseMap<mlir::Attribute, mlir::OwningOpRef<mlir::Operation *>>
      randomObjectExpressions;
  using RandomObjectPositions =
      llvm::DenseMap<std::pair<mlir::Operation *, mlir::Attribute>,
                     RandomObjectPosition>;
  RandomObjectPositions randomObjectPositions;
  /// The bits of all variables that expressions are evaluated for.
  mlir::Value candidateAssignment;
  llvm::DenseMap<mlir::Operation *, SafeConstraintValue> safeRawStateValues;
  llvm::DenseMap<mlir::Operation *, SafeConstraintValue> safeArithmeticValues;
  llvm::DenseMap<mlir::Operation *, SafeConstraintValue>
      safeRawArithmeticValues;
  unsigned safeEvaluationDepth = 0;
  bool freezeSafeStateValues = true;
  bool preserveArithmeticSource = false;
  // Several source calls can share an arbitrarily deep guard ancestry. Keep
  // one persistent prefix per branch, rather than rescan and rebuild all its
  // enclosing predicates independently for every call and priority input.
  struct GuardPrefix {
    size_t previous = 0;
    mlir::Operation *owner = nullptr;
    mlir::Operation *predicate = nullptr;
    bool positive = true;
    bool expressionBranch = false;
    std::optional<uint32_t> block;
  };
  mlir::SmallVector<GuardPrefix> guardPrefixes;
  llvm::DenseMap<mlir::Operation *, size_t> guardEntryPrefixes;
  llvm::DenseMap<mlir::Operation *, size_t> guardChildPrefixes;
  llvm::DenseMap<size_t, mlir::Value> nativeGuardValues;
  mlir::SmallVector<size_t> emittedNativeGuardPrefixes;
  llvm::SmallDenseSet<mlir::Operation *> evaluatingNativeCalls;
  llvm::SmallDenseSet<mlir::Value> nonNullReceivers;
  llvm::DenseMap<mlir::Operation *, mlir::Value> argumentInputMasks;
  /// While it lives, evaluated expressions are shared neither with those
  /// before it nor with those after it.
  class SafeValueScope {
  public:
    explicit SafeValueScope(RandomizeLowering &lowering) : lowering(lowering) {
      swap();
    }
    ~SafeValueScope() { swap(); }
    SafeValueScope(const SafeValueScope &) = delete;
    SafeValueScope &operator=(const SafeValueScope &) = delete;

  private:
    void swap() {
      state.swap(lowering.safeStateValues);
      rawState.swap(lowering.safeRawStateValues);
      arithmetic.swap(lowering.safeArithmeticValues);
      rawArithmetic.swap(lowering.safeRawArithmeticValues);
      inputMasks.swap(lowering.argumentInputMasks);
      objectPositions.swap(lowering.randomObjectPositions);
    }
    RandomizeLowering &lowering;
    llvm::DenseMap<mlir::Operation *, SafeConstraintValue> state, rawState,
        arithmetic, rawArithmetic;
    llvm::DenseMap<mlir::Operation *, mlir::Value> inputMasks;
    RandomObjectPositions objectPositions;
  };
  uint64_t remainingStorageMaskOperations;

  mlir::APInt sourceReferences(mlir::Operation *source);
  mlir::APInt sourceFunctionArguments(mlir::Operation *source);
  mlir::APInt priorityInputs(mlir::Operation *source);
  mlir::APInt priorityArguments(mlir::Operation *source);
  mlir::Value guardConstant(bool value);
  mlir::Value guardNot(mlir::Value value);
  mlir::Value guardAnd(mlir::Value lhs, mlir::Value rhs);
  mlir::Value guardOr(mlir::Value lhs, mlir::Value rhs);
  mlir::Value unionGuardInputs(mlir::Value lhs, mlir::Value rhs);
  mlir::Value selectGuardInputs(mlir::Value condition, mlir::Value inputs);
  mlir::FailureOr<mlir::Value> stateGuard(const SafeConstraintValue &value,
                                          bool positive);
  mlir::FailureOr<size_t> guardEntryPrefix(mlir::Operation *source);
  mlir::FailureOr<size_t> guardChildPrefix(mlir::Operation *source);
  mlir::FailureOr<mlir::Value> nativeGuardPrefixValue(size_t index);
  mlir::FailureOr<mlir::Value> nativeGuardValue(mlir::Operation *source);
  bool selectedStorage(mlir::Operation *source);
  mlir::FailureOr<mlir::Value> selectedStorageInputs(mlir::Operation *source);
  mlir::FailureOr<mlir::Value> liveArgumentInputs(mlir::Operation *source);

  // Priority contexts, soft constraints and dist weights.
  struct CreationCheck {
    mlir::Value valid;
    uint32_t block;
  };
  mlir::SmallVector<CreationCheck> creationChecks;
  bool hasDynamicGuardInputs = false;
  struct SoftDisabler {
    const SoftDisable *declaration;
    // Empty for a match known at compile time. State-selected or aliased
    // references discard the preference only when their selections overlap.
    mlir::Value referenceMatch;
    // The selections depend on the iteration of a foreach around the soft
    // constraint, so the program compares them in each row.
    bool matchesInRow = false;
    uint32_t matchCapture = 0;
  };
  llvm::DenseMap<mlir::Operation *, mlir::SmallVector<SoftDisabler>>
      softDisablers;
  llvm::SmallDenseSet<unsigned> discardAwareSizes;
  struct ConditionalOrderGroup {
    mlir::Operation *source;
    unsigned beforeContext, afterContext;
    mlir::APInt before, references;
    unsigned argumentCall = 0;
    uint32_t origin = 0;
  };
  mlir::SmallVector<ConditionalOrderGroup> conditionalOrderGroups;

  // The serialized program.
  mlir::SmallVector<uint8_t> program;
  bool hasFiniteDomains;
  // Whether an analysis that finds the constraints unsatisfiable applies in the
  // modes that the call runs with.
  mlir::Value provenFailure;
  bool wideProgram;
  uint64_t fallbackAttempts = 1;
  bool completeFallbackDomain = true;
  bool useForeachRankSampler;
  solver::RandomProgramAnalysis analysis;
  bool softProposalExact;
  mlir::SmallVector<mlir::APInt> proposalAssignments;
  static constexpr size_t maxMaterializedAssignmentTableSize = 16;
  mlir::APInt aggregateMask;
  bool validAssignmentTable;
  bool powerOfTwoAssignmentTable;
  struct SolveBeforeTableNode {
    mlir::SmallVector<unsigned> children;
    mlir::SmallVector<mlir::APInt> assignments;
  };
  mlir::SmallVector<SolveBeforeTableNode> solveBeforeTableNodes;
  std::optional<unsigned> solveBeforeTableRoot;
  struct ProposalAssignmentTable {
    mlir::APInt mask;
    mlir::SmallVector<mlir::APInt> assignments;
  };

  unsigned buildSolveBeforeTable(mlir::ArrayRef<mlir::APInt> rows,
                                 unsigned layer);

  // Proposal tables, domains and definitions.
  mlir::SmallVector<ProposalAssignmentTable> proposalAssignmentTables;
  mlir::APInt proposalAssignmentTableMask;
  bool validAssignmentTables;
  mlir::SmallVector<unsigned> solveBeforeComponentTableRoots;
  struct ProposalDomain {
    uint32_t offset;
    unsigned width;
    uint64_t lower;
    uint64_t cardinality;
    bool powerOfTwo;
    bool isSigned;
  };
  mlir::SmallVector<ProposalDomain> proposalDomains;
  struct ProposalFiniteDomain {
    uint32_t offset;
    const Property *property;
    uint64_t cardinality;
  };
  mlir::SmallVector<ProposalFiniteDomain> proposalFiniteDomains;
  struct ProposalCaptureDomain {
    uint32_t offset;
    unsigned width;
    std::optional<uint32_t> lowerCapture;
    std::optional<uint32_t> upperCapture;
    bool lowerExclusive;
    bool upperExclusive;
    bool isSigned;
    std::optional<uint64_t> staticLower;
    std::optional<uint64_t> staticUpper;
    mlir::Value lower;
    mlir::Value cardinality;
  };
  mlir::SmallVector<ProposalCaptureDomain> proposalCaptureDomains;
  struct ProposalAlias {
    uint32_t targetOffset;
    uint32_t sourceOffset;
    unsigned width;
  };
  mlir::SmallVector<ProposalAlias> proposalAliases;
  struct ProposalDefinition {
    uint32_t targetOffset;
    unsigned width;
    uint32_t expressionBegin;
    uint32_t expressionEnd;
  };
  mlir::SmallVector<ProposalDefinition> proposalDefinitions;
  mlir::Value sampledSolveBeforeAssignment;
  mlir::Value sampledComponentAssignment;
  mlir::Value sampledDistAssignment;
  mlir::APInt sampledDistMask;
  bool exactProposal;
  bool weightedRequiresRuntime;
  bool solveBeforeRequiresRuntime;

  uint32_t canonicalProposalField(uint32_t offset, unsigned width);
  static bool isDefinitionUnary(uint8_t opcode);
  static bool isDefinitionBinary(uint8_t opcode);
  mlir::Value selectAssignmentTable(mlir::ArrayRef<mlir::APInt> assignments,
                                    mlir::Value index);
  mlir::FailureOr<mlir::Value>
  materializeProposal(mlir::Value rawAssignment,
                      mlir::ArrayRef<mlir::Value> domainIndices);

  // The sampler.
  // talos-sim-compile-random-plans appends the compiled sampling plan to
  // this residual program. All cyclic stages specialize the same relation;
  // reuse its attribute rather than copying the program for each field.
  mlir::StringAttr samplerProgram;
  mlir::SmallVector<mlir::Value> cyclicMasks;
  mlir::SmallVector<mlir::Value> cyclicKeys;
  mlir::SmallVector<mlir::Value> cyclicPositions;
  mlir::SmallVector<mlir::Value> cyclicDomains;
  mlir::Block *cyclicPlanEntry;
  mlir::Block *disabledCheckBlock;
  mlir::Value start;
  /// The first assignment to try. Null if getModeStart() computes it.
  mlir::Value modeStart;
  /// The state of the generator before the draw of the first assignment.
  mlir::Value modeDrawState;
  mlir::Value modeState;
  mlir::Block *modeSamplingDispatchBlock;
  mlir::SmallVector<mlir::Value> sampledDomainIndices;
  mlir::Block *dispatchBlock;
  mlir::Block *loop;
  mlir::Block *advance;
  mlir::Block *fallbackBlock;
  mlir::Block *modeLoop;
  mlir::Block *modeAdvance;
  mlir::Block *modeFallbackBlock;
  mlir::Block *commit;
  mlir::Block *postBlock;
  mlir::Block *failedBlock;
  mlir::Block *doneBlock;
  mlir::Block *foreachRankEntry;
  mlir::Block *singleRandCLoop = nullptr;
  mlir::Block *singleRandCAdvance = nullptr;
  mlir::Block *singleRandCCommit = nullptr;
  mlir::Value counter;
  mlir::Value attempt;
  mlir::SmallVector<mlir::Value> loopSampledDomainIndices;
  mlir::Value fallbackStart;
  mlir::Value modeCounter;
  mlir::Value modeAttempt;
  mlir::Value modeFallbackStart;
  mlir::Value commitCounter;
  mlir::Value doneResult;
  struct ConstraintCheck {
    mlir::Value hard;
    mlir::Value preferred;
  };

  mlir::StringAttr getSamplerProgram();
  mlir::Value sampleBoundedIndex(uint64_t cardinality, mlir::Value draw,
                                 mlir::Value &streamState);
  mlir::Value sampleDynamicBoundedIndex(mlir::Value cardinality,
                                        mlir::Value draw,
                                        mlir::Value &streamState);
  mlir::SmallVector<mlir::Value>
  sampleProposalDomainIndices(mlir::Value &streamState);

  // The constraint check.
  mlir::FailureOr<ConstraintCheck>
  materializeConstraintCheck(mlir::Value assignment);
};

} // namespace talos::simlowering

#endif // TALOS_LIB_CONVERSION_TALOSTOSIMULATION_RANDOMIZELOWERING_H
