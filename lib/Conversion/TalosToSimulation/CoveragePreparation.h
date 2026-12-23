//===- CoveragePreparation.h - Coverage preparation -------------*- C++ -*-===//
//
// The state of preparing a module's native coverage schema
// (talos-sim-prepare-coverage), and the phases that do it, in these files:
// - PrepareCoverage.cpp: the pass, CoveragePreparation::run(), which calls the
//   phases in order, the coverage inputs, the scope inventory and the schema's
//   serialization, and the helpers several files call;
// - PrepareCoverageLine.cpp: line coverage;
// - PrepareCoverageAssertion.cpp: assertion coverage;
// - PrepareCoverageFsm.cpp: FSM state coverage and the FSM pragmas;
// - PrepareCoverageToggle.cpp: toggle coverage and its bit layouts;
// - PrepareCoverageFunctional.cpp: functional coverage: covergroup types,
//   formals, items, options and expressions, and the functional records;
// - PrepareCoverageCross.cpp: cross items, their predicates and plans;
// - PrepareCoverageCoverpoint.cpp: coverpoint items, their bins and
//   transition programs.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_LIB_CONVERSION_TALOSTOSIMULATION_COVERAGEPREPARATION_H
#define TALOS_LIB_CONVERSION_TALOSTOSIMULATION_COVERAGEPREPARATION_H

#include "CoverageOrdering.h"
#include "talos/Coverage/CoverageDatabase.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Talos/TalosOps.h"

#include "mlir/IR/BuiltinAttributes.h"
#include "mlir/IR/BuiltinOps.h"

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/STLFunctionalExtras.h"
#include "llvm/ADT/SmallBitVector.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringRef.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>

namespace talos {

using simlowering::coverageOrderKey;
using simlowering::sortCoverageRecords;

struct PrefixMap {
  std::string from;
  std::string to;
};

/// Metric families selectable by --coverage, rules, and source directives,
/// indexed by coverageMetricIndex.
static constexpr unsigned kCoverageMetricCount = 5;

struct CoverageRule {
  llvm::SmallBitVector metrics =
      llvm::SmallBitVector(kCoverageMetricCount, true);
  std::optional<std::string> file;
  std::optional<std::string> hierarchy;
  std::string reason;
};

struct CoverageConfiguration {
  llvm::SmallVector<CoverageRule> includes;
  llvm::SmallVector<CoverageRule> excludes;
};

struct DirectiveInterval {
  uint32_t beginLine = 0;
  uint32_t endLine = 0;
  std::string reason;
};

struct CoverageDirectiveFile {
  std::array<llvm::SmallVector<DirectiveInterval>, kCoverageMetricCount>
      intervals;
};

struct SourceRange {
  std::string startFile;
  std::string endFile;
  std::string macroName;
  uint32_t startLine = 0;
  uint32_t startColumn = 0;
  uint32_t endLine = 0;
  uint32_t endColumn = 0;
};

struct MacroFrame {
  uint64_t node = 0;
  std::string name;
  std::optional<SourceRange> definition;
  std::optional<SourceRange> invocation;
};

struct SourceInfo {
  SourceRange expanded;
  std::optional<SourceRange> original;
  llvm::SmallVector<MacroFrame, 2> macroFrames;
};

struct ScopeInventory {
  llvm::DenseMap<uint64_t, uint64_t> ids;
  llvm::DenseMap<uint64_t, std::string> hierarchies;
  llvm::DenseMap<uint64_t, uint32_t> kinds;
};

// Defined in PrepareCoverage.cpp.

/// `hash` extended with the length and the bytes of `text`.
uint64_t appendText(uint64_t hash, llvm::StringRef text);

/// The nonzero stable hash of a `kind` and an `identity`.
uint64_t stableID(llvm::StringRef kind, llvm::StringRef identity);

/// `path` with its separators normalized and the first mapping whose `from`
/// prefixes it applied.
std::string applyPrefixMaps(llvm::StringRef path,
                            llvm::ArrayRef<PrefixMap> mappings);

/// Whether `rule` selects `metric` in `file` and `hierarchy`.
bool matchesRule(const CoverageRule &rule, unsigned metric,
                 llvm::StringRef file, llvm::StringRef hierarchy);

/// The reason of the last-starting `metric` directive interval of `range`'s
/// start file that covers `range`'s start line, if any.
std::optional<llvm::StringRef>
directiveReason(const llvm::StringMap<CoverageDirectiveFile> &files,
                unsigned metric, const SourceRange &range);

/// The source range `attribute` holds, as a source range type or its
/// dictionary encoding, if it is well formed and has start and end lines.
std::optional<SourceRange> decodeSourceRange(mlir::Attribute attribute);

/// The expanded and original source ranges of `operation` and the macro
/// expansion frames of it and its nested operations (not those of a nested
/// executable statement), if it has a source range.
std::optional<SourceInfo> getSourceInfo(mlir::Operation *operation);

/// `hash` extended with `range`, its files' prefix maps applied.
uint64_t appendSourceRange(uint64_t hash, const SourceRange &range,
                           llvm::ArrayRef<PrefixMap> prefixMaps);

/// `hash` extended with whether `range` is present and then with it.
uint64_t appendOptionalSourceRange(uint64_t hash,
                                   const std::optional<SourceRange> &range,
                                   llvm::ArrayRef<PrefixMap> prefixMaps);

/// The source range of `operation`, else the point of its file location.
std::optional<SourceRange> getSiteRange(mlir::Operation *operation);

/// Whether `operation` is a statement that has a simulator execution
/// obligation and so a line coverage point.
bool isExecutableStatement(mlir::Operation *operation);

// Defined in PrepareCoverageFunctional.cpp.

/// The operand of `expression` when it is the implicit cast of a bins or
/// intersect range endpoint to the effective coverpoint type (IEEE 1800-2023
/// 19.5.7): to a packed type of `effectiveWidth` bits, or to the real
/// `effectiveType` from a real or packed operand; else `expression`. The first
/// operand of a tolerance range keeps the cast of an integral value to a real
/// type.
mlir::Operation *peelFunctionalValueCast(mlir::Operation *expression,
                                         uint64_t effectiveWidth,
                                         mlir::Type effectiveType,
                                         bool isToleranceCenter = false);

/// The digest of `operation`'s semantics: the names and attributes of it and
/// its nested operations, without ids, symbol names, source ranges and
/// coverage metadata.
coverage::Digest functionalSemanticDigest(mlir::Operation *operation);

/// The stable id, nonzero and below 2^63, of a functional coverage entity of
/// `kind` that `owner` owns, from `operation`'s semantic identity.
uint64_t stableFunctionalEntityID(llvm::StringRef kind, uint64_t owner,
                                  mlir::Operation *operation);

/// The stable id, nonzero and below 2^63, of a functional coverage expression:
/// its owner and role, its source ranges and macro frames (`prefixMaps`
/// applied to their files), and its semantic digest.
uint64_t stableFunctionalExpressionID(
    uint64_t owner, coverage::FunctionalExpressionOwnerKind ownerKind,
    coverage::FunctionalExpressionRole role, uint32_t ownerOrdinal,
    uint32_t ownerSubordinal, mlir::Operation *operation,
    const coverage::Digest &semanticDigest,
    llvm::ArrayRef<PrefixMap> prefixMaps);

/// The state of preparing one covergroup declaration, which the phases of
/// CoveragePreparation::prepareCovergroup() share; it starts each declaration
/// with a fresh one.
struct CovergroupState {
  struct CoverpointBinTarget {
    uint64_t item = 0;
    uint64_t bin = 0;
    mlir::Operation *coverpoint = nullptr;
  };

  /// The covergroup declaration being prepared.
  sim::SimCovergroupDeclOp declaration;

  // Its schema type, semantic covergroup and hierarchy; the next item ordinal,
  // the items' ids and hierarchies, the coverpoints' item ids, operations and
  // bin targets by name; the next expression result ordinal of each evaluation
  // phase.
  uint64_t typeID = 0;
  ir::SVCovergroupTypeOp semanticCovergroup;
  std::string typeHierarchy;
  uint32_t itemOrdinal = 0;
  llvm::DenseMap<mlir::Operation *, uint64_t> functionalItemIDs;
  llvm::DenseMap<mlir::Operation *, std::string> functionalItemHierarchies;
  llvm::StringMap<uint64_t> coverpointItemIDs;
  llvm::StringMap<mlir::Operation *> coverpointOperations;
  llvm::StringMap<CoverpointBinTarget> coverpointBinTargets;
  uint32_t sampleResultOrdinal = 0;
  uint32_t constructorResultOrdinal = 0;
  uint32_t eventResultOrdinal = 0;
  uint32_t optionResultOrdinal = 0;
};

/// The work of talos-sim-prepare-coverage on one module: inventories its
/// coverage obligations and emits the native schema. The pass builds one and
/// runs it.
class CoveragePreparation : private CovergroupState {
public:
  explicit CoveragePreparation(mlir::ModuleOp module) : module(module) {}

  void run();

  /// Whether run() reported an error.
  bool hasFailed() const { return passFailed; }

private:
  // Functional coverage records whose pooled rows are appended to the schema
  // once every covergroup is prepared, and the type identity of an enumeration.
  struct PendingValueSet {
    coverage::FunctionalValueSet set;
    llvm::SmallVector<coverage::FunctionalValueAtom> atoms;
    llvm::SmallVector<coverage::FunctionalValueLimb> limbs;
  };
  struct PendingCrossPlan {
    coverage::CrossPlan plan;
    llvm::SmallVector<coverage::CrossTarget> targets;
    llvm::SmallVector<coverage::CrossBinPlan> bins;
    llvm::SmallVector<coverage::CrossSelectorNode> selectors;
    llvm::SmallVector<coverage::CrossPredicateNode> predicates;
    llvm::SmallVector<uint64_t> predicateOperands;
    llvm::SmallVector<coverage::CrossSelectorOperand> selectorOperands;
  };
  struct PendingTransitionAlternative {
    coverage::TransitionAlternative alternative;
    llvm::SmallVector<coverage::TransitionStep> steps;
  };
  struct PendingTransitionProgram {
    coverage::TransitionProgram program;
    llvm::SmallVector<PendingTransitionAlternative> alternatives;
  };
  using EnumIdentity = std::pair<mlir::Type, mlir::Attribute>;

  // The phases of run(), in order, inside run()'s semantic type scope (its
  // ScopedSemanticTypeIndex). A phase that fails calls signalPassFailure()
  // and returns; run() then stops.

  /// Parses the coverage directives of every source file the module lists or an
  /// operation's source range, source file, location or macro expansion frame
  /// names; then the coverage configuration and the source path prefix maps.
  void parseCoverageInputs();

  /// Starts the schema: gives each scope of each design its stable coverage id,
  /// records it with its parent, name and kind, and indexes the design's scopes
  /// for the metrics.
  void inventoryScopes();

  /// Line coverage: a point for each executable statement of a code unit's
  /// functions and for the entry of each continuous function, with its stable
  /// id and source files. Applies the configuration's rules and the source
  /// directives as exclusions, numbers the points, marks their operations and
  /// keeps their functions alive.
  void prepareLineCoverage();

  /// Assertion coverage: a point for each elaborated assert, assume, cover and
  /// expect statement, with its exclusions; the points follow the line points.
  void prepareAssertionCoverage();

  /// FSM state coverage of the FSMs that pragmas identify: their states, with
  /// stable ids and exclusions, bound to the current-state signals.
  void prepareFsmCoverage();

  /// Toggle coverage of the static variables and nets of module, interface and
  /// program scopes: their objects and dimensions, with exclusions; binds each
  /// included object's state bits to its toggle bits, and records the bit count
  /// and the initial value of every bit.
  void prepareToggleCoverage();

  /// Functional coverage: the types, items, bins and expressions of every
  /// covergroup declaration, with their execution plans; then the cross plans,
  /// transition programs and virtual interface scopes; then sorts the
  /// functional records.
  void prepareFunctionalCoverage();

  /// Sorts the schema's source files, scopes and exclusions, removes the
  /// coverage source types from every operation (topology retained them for
  /// toggle coverage), and stores the serialized schema on the module.
  void serializeSchema();

  // The phases of prepareFunctionalCoverage(), in order; it stops after one
  // that fails.

  /// Checks the language version, notes whether a rule includes functional
  /// coverage, and indexes what the covergroups read: the runtime classes and
  /// covergroup schema types by symbol, the semantic covergroups by simulation
  /// symbol, and the enumerators by type identity.
  void indexFunctionalSources();

  /// Prepares each covergroup declaration of each design: its schema type,
  /// items, bins, expressions, formals and options with their execution plans,
  /// collecting the pending value sets, cross plans and transition programs.
  void prepareCovergroups();

  /// Appends the pending cross plans in item order, rebasing their pooled
  /// targets, bins, selectors, predicates and operands onto the schema's pools.
  void appendCrossPlans();

  /// Appends the pending transition programs in bin order, rebasing their
  /// alternatives and steps onto the schema's pools.
  void appendTransitionPrograms();

  /// Records the virtual interface scope of each instance whose interface a
  /// covergroup references, sorts the functional records (repacking the
  /// predicate operands the node order permutes), appends the pending value
  /// sets in id order, and sorts the source ranges.
  void finishFunctionalRecords();

  // prepareCovergroups()' work on one covergroup declaration:
  // prepareCovergroup() and its phases, in order; it stops after one that
  // fails.

  /// Prepares the covergroup declaration `covergroup` of a design, with a fresh
  /// CovergroupState; resolveScope gives the coverage scope of a hierarchical
  /// name in that design.
  void
  prepareCovergroup(sim::SimCovergroupDeclOp covergroup,
                    llvm::function_ref<uint64_t(llvm::StringRef)> resolveScope);

  /// Checks the declaration's schema type id (unique, and its semantic
  /// covergroup's), finds its semantic covergroup and hierarchy (an embedded
  /// covergroup's is its class property's), and appends its functional type in
  /// the scope resolveScope gives that hierarchy, with its base type.
  void registerCovergroupType(
      llvm::function_ref<uint64_t(llvm::StringRef)> resolveScope);

  /// Adds the expressions of the covergroup's sampling event: the signal events
  /// of a clocking event, or the targets of a block event with their begin or
  /// end kind.
  void inventorySamplingEvent();

  /// Adds the covergroup's constructor and sample formals, numbered per kind,
  /// with the layouts of the interface, container, class and aggregate types
  /// they use and the expressions of their defaults.
  void inventoryFormals();

  /// Adds the covergroup's coverpoints and crosses in source order, with their
  /// ids, hierarchies and the coverpoints' bin targets, before any plan is
  /// built: a cross may name a later coverpoint.
  void inventoryItems();

  /// Prepares the covergroup's members in source order: each option of the
  /// group, and each cross and coverpoint with its bins, expressions and
  /// execution plans.
  void prepareItems();

  /// Prepares a cross of the covergroup, for prepareItems(): its options, iff
  /// expression and tuple layout, and its bins' selectors and predicates, into
  /// a pending cross plan.
  void prepareCross(ir::SVCoverCrossSymbolOp cross);

  /// Prepares a coverpoint of the covergroup, for prepareItems(): its options
  /// and expressions, the automatic bins of an enumeration without named bins,
  /// and each bin with its value set or transition program and its plan.
  void prepareCoverpoint(ir::SVCoverpointSymbolOp coverpoint);

  /// Records that the pass fails. The pass reports it after run() returns.
  void signalPassFailure() { passFailed = true; }
  mlir::MLIRContext &getContext() { return *module.getContext(); }

  // The parsing of one source file's coverage directives, once, and of the
  // files a source range starts and ends in.
  mlir::LogicalResult parseDirectiveFile(llvm::StringRef path);
  mlir::LogicalResult parseDirectiveRange(const SourceRange &range);

  // A source file's id: its stored path (the prefix maps applied) is added to
  // the schema on first use.
  mlir::FailureOr<uint64_t> internFile(llvm::StringRef originalPath);

  // The type identity of an enumeration, and the name reports give a
  // covergroup type.
  static EnumIdentity enumIdentity(mlir::Operation *owner, mlir::Type type);
  static std::string reportName(llvm::StringRef explicitName,
                                llvm::StringRef hierarchy);

  // The addition of a covergroup expression to the schema, with the next result
  // ordinal of its evaluation phase; its id and plan are set on the expression.
  mlir::LogicalResult addFunctionalExpression(
      mlir::Operation *expression, uint64_t owner,
      coverage::FunctionalExpressionOwnerKind ownerKind,
      coverage::FunctionalExpressionRole role,
      coverage::FunctionalExpressionEvaluationPhase phase,
      uint32_t ownerOrdinal, uint32_t ownerSubordinal,
      std::optional<coverage::FunctionalExpressionResultKind> forcedResult =
          std::nullopt,
      std::optional<uint32_t> forcedBitWidth = std::nullopt,
      std::optional<coverage::CoverageSignedness> forcedSignedness =
          std::nullopt,
      uint32_t expressionFlags = 0);

  // The addition of the upper bound of a value range, after its lower bound.
  // The bounds of a tolerance range both have the type of its first operand
  // (IEEE 1800-2023 11.4.13).
  mlir::LogicalResult
  addFunctionalUpperBound(ir::SVValueRangeExpressionOp range,
                          mlir::Operation *lower, mlir::Operation *upper,
                          uint64_t valueSet, uint32_t atomOrdinal);

  // The addition of a covergroup option to the schema, with its typed plan and
  // the expression of its value.
  mlir::LogicalResult addFunctionalOption(
      ir::SVCoverageOptionOp option, uint64_t owner,
      coverage::FunctionalConfigurationOptionOwnerKind ownerKind,
      ir::SVCoverageOptionOwnerKind expectedOwnerKind);

  // A bin's source ranges and, when the coverage configuration's rules or a
  // source directive exclude it, its exclusion.
  mlir::LogicalResult inventoryFunctionalBinSource(mlir::Operation *sourceOwner,
                                                   uint64_t binID,
                                                   llvm::StringRef hierarchy);

  mlir::ModuleOp module;
  bool passFailed = false;

  // The coverage directives of each source file, the coverage configuration,
  // and the source path prefix maps.
  llvm::StringMap<CoverageDirectiveFile> directiveFiles;
  mlir::FailureOr<CoverageConfiguration> coverageConfiguration;
  llvm::SmallVector<PrefixMap> prefixMaps;

  // The schema, the scope inventory of each design, and the source files' ids
  // by stored path and stored paths by id.
  coverage::Database schema;
  llvm::DenseMap<mlir::Operation *, ScopeInventory> scopeInventories;
  llvm::StringMap<uint64_t> fileIDs;
  llvm::DenseMap<uint64_t, std::string> filePaths;

  // Functional coverage: the language version, whether a rule includes
  // functional coverage, the owners of the ids, the type ids, the runtime
  // classes, covergroup types and semantic covergroups by name, the selector
  // and value set owners, the pending value sets, cross plans and transition
  // programs, and the enumerators by type identity.
  uint32_t languageVersion = 2017;
  bool hasFunctionalIncludes = false;
  llvm::DenseMap<uint64_t, mlir::Operation *> typeOwners;
  llvm::DenseMap<uint64_t, mlir::Operation *> itemOwners;
  llvm::DenseMap<uint64_t, mlir::Operation *> binOwners;
  llvm::DenseMap<uint64_t, mlir::Operation *> expressionOwners;
  llvm::DenseMap<uint64_t, mlir::Operation *> formalOwners;
  llvm::DenseMap<mlir::Type, std::pair<uint64_t, uint32_t>> aggregateTypeIDs;
  llvm::DenseMap<uint64_t, mlir::Type> aggregateTypesByID;
  llvm::DenseMap<mlir::Type, uint64_t> containerTypeIDs;
  llvm::DenseMap<uint64_t, mlir::Type> containerTypesByID;
  llvm::DenseMap<mlir::Type, uint64_t> classTypeIDs;
  llvm::DenseMap<uint64_t, mlir::Type> classTypesByID;
  llvm::DenseMap<mlir::Type, uint64_t> virtualTypeIDs;
  llvm::DenseMap<uint64_t, mlir::Type> virtualTypesByID;
  llvm::DenseMap<mlir::StringAttr, uint64_t> interfaceTypeIDs;
  llvm::DenseMap<uint64_t, mlir::StringAttr> interfaceNamesByID;
  llvm::DenseMap<mlir::StringAttr, uint64_t> runtimeClassIDs;
  llvm::DenseMap<mlir::StringAttr, uint64_t> covergroupTypeIDs;
  llvm::DenseMap<uint64_t, mlir::Operation *> selectorOwners;
  llvm::SmallVector<PendingValueSet> pendingValueSets;
  llvm::SmallVector<PendingCrossPlan, 0> pendingCrossPlans;
  llvm::SmallVector<PendingTransitionProgram, 0> pendingTransitionPrograms;
  llvm::DenseMap<uint64_t, mlir::Operation *> valueSetOwners;
  llvm::StringMap<ir::SVCovergroupTypeOp> semanticCovergroups;
  llvm::DenseMap<EnumIdentity, llvm::SmallVector<ir::SVEnumValueSymbolOp>>
      enumDeclarations;
};

} // namespace talos

#endif // TALOS_LIB_CONVERSION_TALOSTOSIMULATION_COVERAGEPREPARATION_H
