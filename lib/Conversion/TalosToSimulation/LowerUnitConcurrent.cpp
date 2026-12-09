//===- LowerUnitConcurrent.cpp - AOT concurrent assertion monitors -------===//
//
// Compiles the bounded single-clock SVA slice and selected common persistent
// forms into ordinary simulation SSA. Runtime state is a compact bitset or an
// aggregate token DFA carried across clock suspensions; the runtime has no
// temporal interpreter and no solver dependency.
//
//===----------------------------------------------------------------------===//

#include "LowerUnit.h"
#include "PropertyAutomaton.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/ScheduleMetadata.h"

#include "talos/Runtime/StableHandle.h"
#include "talos/Solver/ConstraintSolver.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/ScopeExit.h"
#include "llvm/Support/SaveAndRestore.h"

#include <optional>
#include <string>
#include <thread>
#include <utility>

using namespace mlir;

namespace talos::simlowering {
namespace {

static Operation *unwrapAssertionInstance(Operation *operation);

Value createPreponedSnapshotEvent(OpBuilder &builder, Location location,
                                  Value context) {
  return sim::SimContextEventOp::create(
      builder, location, sim::EventType::get(builder.getContext()), context,
      builder.getI64IntegerAttr(TALOS_RT_STABLE_HANDLE_PREPONED_EVENT));
}

struct FiniteSequenceWindows {
  struct Term {
    Operation *predicate;
    unsigned minDelay;
    unsigned maxDelay;
  };
  SmallVector<Term> terms;
  unsigned horizon = 1;
};

static std::optional<FiniteSequenceWindows>
compileFiniteSequenceWindows(Operation *property) {
  auto concat = dyn_cast<semantic::SVSequenceConcatExprOp>(property);
  if (!concat)
    return std::nullopt;
  auto children = getChildren(concat);
  auto delays = concat.getDelays();
  if (children.size() < 2 || children.size() != delays.size())
    return std::nullopt;
  FiniteSequenceWindows result;
  for (auto [index, operands] :
       llvm::enumerate(llvm::zip_equal(children, delays))) {
    auto [child, attr] = operands;
    auto simple = dyn_cast<semantic::SVSimpleAssertionExprOp>(child);
    if (!simple || simple.getHasRepetition())
      return std::nullopt;
    auto predicate = getChildren(simple);
    if (predicate.size() != 1 ||
        isa<semantic::SVAssertionInstanceExpressionOp>(predicate.front()))
      return std::nullopt;
    auto delay = cast<DictionaryAttr>(attr);
    if (delay.getAs<BoolAttr>("is_unbounded").getValue())
      return std::nullopt;
    int64_t min = delay.getAs<IntegerAttr>("min").getInt();
    int64_t max = delay.getAs<IntegerAttr>("max").getInt();
    if (min < 0 || max < min || (!index && max != 0) ||
        max > kMaxBoundedMonitorCycles - result.horizon)
      return std::nullopt;
    result.horizon += max;
    result.terms.push_back({predicate.front(), static_cast<unsigned>(min),
                            static_cast<unsigned>(max)});
  }
  return result;
}

/// One deterministic bounded sequence. Each clock age contains the boolean
/// expressions that must all hold at that age. Empty ages represent ## gaps.
struct FixedSequenceAge {
  struct CaseGuard {
    Operation *selector = nullptr;
    Operation *label = nullptr;
    bool negated = false;
  };

  SmallVector<Operation *, 2> predicates;
  SmallVector<Operation *, 2> negatedPredicates;
  SmallVector<CaseGuard, 2> caseGuards;
  SmallVector<Operation *, 2> matchItems;
};

struct FirstMatchGroupComponent {
  Operation *operation = nullptr;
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
  SmallVector<FirstMatchGroupComponent, 4> groupPath;
  uint64_t age = 0;
};

struct FixedSequence {
  SmallVector<FixedSequenceAge, 8> ages;
  SmallVector<FirstMatchBoundary, 2> firstMatchBoundaries;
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

static void appendObserverRequest(sim::SimFuncOp function, schedule::Field name,
                                  FlatSymbolRefAttr evaluator) {
  SmallVector<Attribute, 2> requests;
  if (auto existing = schedule::get<ArrayAttr>(function, name))
    llvm::append_range(requests, existing);
  if (!llvm::is_contained(requests, evaluator))
    requests.push_back(evaluator);
  schedule::set(function, name,
                ArrayAttr::get(function.getContext(), requests));
}

struct BooleanMinimizationStats {
  size_t alternativesBefore = 0;
  size_t alternativesAfter = 0;
  size_t literalsBefore = 0;
  size_t literalsAfter = 0;
  uint64_t solverQueries = 0;
  StringRef backend;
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
  Operation *clock = nullptr;
  SmallVector<Operation *, 2> predicates;
  uint8_t delay = 0;
  /// A mismatch in an implication antecedent stage is a vacuous success.
  bool antecedent = false;
  SmallVector<Operation *, 2> matchItems;
};

struct MultiClockSequence {
  SmallVector<MultiClockSequenceStage, 4> stages;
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

using FixedSequenceAlternatives = SmallVector<FixedSequence, 4>;

static constexpr size_t maxFixedSequenceAlternatives = 256;

static LogicalResult appendFixedSequence(FixedSequence &result,
                                         const FixedSequence &nested,
                                         uint64_t offset);

/// IEEE 1800-2023 16.6 reads a sequence Boolean like an `if` condition: X, Z
/// and 0 are false. For a two-state operand, `!x` is therefore exactly the
/// negation of `x`, so a sequence records it as `x` negated and Boolean
/// minimization can pair it with `x`. A four-state operand is not: X makes both
/// `x` and `!x` false, so that negation stays an opaque literal.
static Operation *getTwoStateLogicalNotOperand(Operation *predicate) {
  auto unary = dyn_cast<semantic::SVUnaryExpressionOp>(predicate);
  if (!unary ||
      unary.getOperatorKind() != semantic::SVUnaryOperator::LogicalNot)
    return nullptr;
  SmallVector<Operation *> children = getChildren(unary);
  if (children.size() != 1)
    return nullptr;
  auto type = children.front()->getAttrOfType<TypeAttr>("semantic_type");
  if (!type ||
      !isa<semantic::IntegralType, semantic::RangedPackedArrayType,
           semantic::PackedArrayType>(type.getValue()) ||
      isFourStateSemanticType(type.getValue()))
    return nullptr;
  return children.front();
}

static bool isSingleBooleanAge(const FixedSequence &sequence) {
  return sequence.ages.size() == 1 &&
         sequence.ages.front().matchItems.empty() &&
         sequence.ages.front().caseGuards.empty() &&
         sequence.ages.front().predicates.size() +
                 sequence.ages.front().negatedPredicates.size() ==
             1;
}

static FixedSequence negateSingleBooleanSequence(FixedSequence sequence) {
  assert(isSingleBooleanAge(sequence));
  std::swap(sequence.ages.front().predicates,
            sequence.ages.front().negatedPredicates);
  return sequence;
}

/// Whether an exact trace is one nonvacuous propositional cube. Such cubes
/// can be complemented and combined without changing a temporal endpoint,
/// action ordering, or match multiplicity.
static bool isOneCycleBooleanCube(const FixedSequence &sequence) {
  if (sequence.ages.size() != 1 || sequence.emptyMatch ||
      sequence.vacuousSuccess || sequence.hasIntrinsicEndStrength ||
      !sequence.firstMatchBoundaries.empty() ||
      !sequence.ages.front().matchItems.empty())
    return false;
  const FixedSequenceAge &age = sequence.ages.front();
  return !age.predicates.empty() || !age.negatedPredicates.empty() ||
         !age.caseGuards.empty();
}

/// Complement a DNF of one-cycle Boolean cubes exactly. De Morgan turns each
/// source cube into a disjunction of inverted literals; distributing those
/// clauses constructs the complemented DNF. The compiler-side minimizer may
/// then use Z3 to remove redundant products before monitor SSA is emitted.
static FailureOr<FixedSequenceAlternatives>
complementOneCycleBooleanDNF(ArrayRef<FixedSequence> alternatives) {
  if (alternatives.empty() ||
      llvm::any_of(alternatives, [](const FixedSequence &alternative) {
        return !isOneCycleBooleanCube(alternative);
      }))
    return failure();

  FixedSequenceAlternatives results(1);
  results.front().ages.resize(1);
  for (const FixedSequence &alternative : alternatives) {
    const FixedSequenceAge &age = alternative.ages.front();
    size_t literalCount = age.predicates.size() + age.negatedPredicates.size() +
                          age.caseGuards.size();
    if (results.size() > maxFixedSequenceAlternatives / literalCount)
      return failure();

    FixedSequenceAlternatives expanded;
    expanded.reserve(results.size() * literalCount);
    for (const FixedSequence &prefix : results) {
      for (Operation *predicate : age.predicates) {
        FixedSequence result = prefix;
        result.ages.front().negatedPredicates.push_back(predicate);
        expanded.push_back(std::move(result));
      }
      for (Operation *predicate : age.negatedPredicates) {
        FixedSequence result = prefix;
        result.ages.front().predicates.push_back(predicate);
        expanded.push_back(std::move(result));
      }
      for (FixedSequenceAge::CaseGuard guard : age.caseGuards) {
        FixedSequence result = prefix;
        guard.negated = !guard.negated;
        result.ages.front().caseGuards.push_back(guard);
        expanded.push_back(std::move(result));
      }
    }
    results = std::move(expanded);
  }
  return results;
}

/// Conjoin two nonvacuous one-cycle Boolean DNFs by Cartesian product. The
/// resulting traces remain nonvacuous.
static FailureOr<FixedSequenceAlternatives>
conjoinOneCycleBooleanDNFs(ArrayRef<FixedSequence> lhs,
                           ArrayRef<FixedSequence> rhs) {
  if (lhs.empty() || rhs.empty() ||
      lhs.size() > maxFixedSequenceAlternatives / rhs.size() ||
      llvm::any_of(lhs,
                   [](const FixedSequence &alternative) {
                     return !isOneCycleBooleanCube(alternative);
                   }) ||
      llvm::any_of(rhs, [](const FixedSequence &alternative) {
        return !isOneCycleBooleanCube(alternative);
      }))
    return failure();

  FixedSequenceAlternatives results;
  results.reserve(lhs.size() * rhs.size());
  for (const FixedSequence &left : lhs) {
    for (const FixedSequence &right : rhs) {
      FixedSequence combined = left;
      const FixedSequenceAge &rightAge = right.ages.front();
      FixedSequenceAge &combinedAge = combined.ages.front();
      llvm::append_range(combinedAge.predicates, rightAge.predicates);
      llvm::append_range(combinedAge.negatedPredicates,
                         rightAge.negatedPredicates);
      llvm::append_range(combinedAge.caseGuards, rightAge.caseGuards);
      combined.vacuousSuccess |= right.vacuousSuccess;
      results.push_back(std::move(combined));
    }
  }
  return results;
}

/// Exact propositional result classes for a one-cycle property. The first
/// index is truth and the second is vacuity. Alternatives inside a class are
/// ordinary nonvacuous Boolean cubes; the class index, rather than each cube,
/// carries the evaluation classification while nested operators are built.
struct OneCyclePropertyDNF {
  FixedSequenceAlternatives alternatives[2][2];
};

static FailureOr<OneCyclePropertyDNF>
compileOneCyclePropertyDNF(Operation *operation,
                           Operation *resolvedClock = nullptr);

/// Return the successful half of an exact property partition in the existing
/// monitor representation. Keeping the two classes separate lets the later
/// Boolean minimizer use Z3 within, but never across, vacuity identity.
static FailureOr<FixedSequenceAlternatives>
flattenOneCyclePropertySuccess(OneCyclePropertyDNF property) {
  FixedSequenceAlternatives &nonvacuous = property.alternatives[true][false];
  FixedSequenceAlternatives &vacuous = property.alternatives[true][true];
  if (nonvacuous.size() > maxFixedSequenceAlternatives - vacuous.size())
    return failure();
  for (FixedSequence &alternative : vacuous)
    alternative.vacuousSuccess = true;
  llvm::append_range(nonvacuous, std::move(vacuous));
  if (nonvacuous.empty())
    return failure();
  return std::move(nonvacuous);
}

/// Conjunction of two bounded property completions. `std::nullopt` denotes
/// the enclosing directive's default sequence strength, so it behaves as the
/// same symbolic Boolean in both operands.
static std::optional<bool>
conjoinIntrinsicEndStrength(std::optional<bool> lhs, std::optional<bool> rhs) {
  if (lhs == true || rhs == true)
    return true;
  if (lhs == false && rhs == false)
    return false;
  return std::nullopt;
}

/// Minimize a same-endpoint property DNF before materializing monitor state.
/// Temporal endpoint identity is deliberately outside the propositional
/// solver: alternatives with different lengths, first_match boundaries, or
/// match-item effects retain their exact source multiplicity and ordering.
static std::optional<BooleanMinimizationStats>
minimizeUniformBooleanAlternatives(FixedSequenceAlternatives &alternatives) {
  if (alternatives.size() < 2)
    return std::nullopt;
  size_t horizon = alternatives.front().ages.size();
  bool vacuousSuccess = alternatives.front().vacuousSuccess;
  std::optional<bool> intrinsicEndStrong =
      alternatives.front().intrinsicEndStrong;
  bool hasIntrinsicEndStrength = alternatives.front().hasIntrinsicEndStrength;
  bool currentTickConsequentStart =
      alternatives.front().currentTickConsequentStart;
  if (horizon == 0 ||
      llvm::any_of(alternatives, [&](const FixedSequence &alternative) {
        return alternative.ages.size() != horizon ||
               alternative.vacuousSuccess != vacuousSuccess ||
               alternative.intrinsicEndStrong != intrinsicEndStrong ||
               alternative.hasIntrinsicEndStrength != hasIntrinsicEndStrength ||
               alternative.currentTickConsequentStart !=
                   currentTickConsequentStart ||
               !alternative.firstMatchBoundaries.empty() ||
               llvm::any_of(alternative.ages, [](const FixedSequenceAge &age) {
                 return !age.matchItems.empty();
               });
      }))
    return std::nullopt;

  struct Atom {
    size_t age = 0;
    Operation *predicate = nullptr;
    FixedSequenceAge::CaseGuard caseGuard;
  };
  DenseMap<std::pair<size_t, Operation *>, uint32_t> atomIds;
  DenseMap<std::pair<size_t, Attribute>, uint32_t> namedAtomIds;
  DenseMap<std::pair<size_t, std::pair<Operation *, Operation *>>, uint32_t>
      caseAtomIds;
  SmallVector<Atom> atoms;
  auto getAtom = [&](size_t age, Operation *predicate) {
    if (auto named = dyn_cast<semantic::SVNamedValueExpressionOp>(predicate)) {
      std::pair<size_t, Attribute> key{age, named.getReferencedSymbolAttr()};
      auto found = namedAtomIds.find(key);
      if (found != namedAtomIds.end())
        return found->second;
      uint32_t id = static_cast<uint32_t>(atoms.size());
      namedAtomIds.try_emplace(key, id);
      atoms.push_back({age, predicate, {}});
      return id;
    }
    std::pair<size_t, Operation *> atom{age, predicate};
    auto [found, inserted] =
        atomIds.try_emplace(atom, static_cast<uint32_t>(atoms.size()));
    if (inserted)
      atoms.push_back({age, predicate, {}});
    return found->second;
  };
  auto getCaseAtom = [&](size_t age, const FixedSequenceAge::CaseGuard &guard) {
    std::pair<size_t, std::pair<Operation *, Operation *>> key{
        age, {guard.selector, guard.label}};
    auto [found, inserted] =
        caseAtomIds.try_emplace(key, static_cast<uint32_t>(atoms.size()));
    if (inserted)
      atoms.push_back({age, nullptr, {guard.selector, guard.label, false}});
    return found->second;
  };

  BooleanMinimizationStats stats;
  stats.alternativesBefore = alternatives.size();
  std::vector<solver::BooleanCube> cubes;
  cubes.reserve(alternatives.size());
  for (const FixedSequence &alternative : alternatives) {
    solver::BooleanCube cube;
    for (auto [age, predicates] : llvm::enumerate(alternative.ages)) {
      for (Operation *predicate : predicates.predicates)
        cube.push_back({getAtom(age, predicate), false});
      for (Operation *predicate : predicates.negatedPredicates)
        cube.push_back({getAtom(age, predicate), true});
      for (const FixedSequenceAge::CaseGuard &guard : predicates.caseGuards)
        cube.push_back({getCaseAtom(age, guard), guard.negated});
    }
    stats.literalsBefore += cube.size();
    cubes.push_back(std::move(cube));
  }

  solver::BooleanDNFAnalysis analysis =
      solver::minimizeBooleanDNF(std::move(cubes));
  // An empty DNF is exactly false. Keep the original contradictory trace so
  // the normal monitor reports failure instead of misdiagnosing compilation.
  if (analysis.cubes.empty())
    return std::nullopt;

  FixedSequenceAlternatives minimized;
  minimized.reserve(analysis.cubes.size());
  for (const solver::BooleanCube &cube : analysis.cubes) {
    FixedSequence alternative;
    alternative.ages.resize(horizon);
    alternative.vacuousSuccess = vacuousSuccess;
    alternative.intrinsicEndStrong = intrinsicEndStrong;
    alternative.hasIntrinsicEndStrength = hasIntrinsicEndStrength;
    alternative.currentTickConsequentStart = currentTickConsequentStart;
    for (solver::BooleanLiteral literal : cube) {
      if (literal.variable >= atoms.size())
        return std::nullopt;
      const Atom &atom = atoms[literal.variable];
      if (atom.predicate) {
        (literal.negated ? alternative.ages[atom.age].negatedPredicates
                         : alternative.ages[atom.age].predicates)
            .push_back(atom.predicate);
      } else {
        FixedSequenceAge::CaseGuard guard = atom.caseGuard;
        guard.negated = literal.negated;
        alternative.ages[atom.age].caseGuards.push_back(guard);
      }
      ++stats.literalsAfter;
    }
    minimized.push_back(std::move(alternative));
  }
  stats.alternativesAfter = minimized.size();
  stats.solverQueries = analysis.solverQueries;
  stats.backend = analysis.backend;
  alternatives = std::move(minimized);
  return stats;
}

/// Minimize independently observable-equivalent Boolean groups. Vacuous and
/// nonvacuous successes cannot be merged, nor can traces with different
/// temporal completion metadata, but each same-class DNF can still use Z3.
/// This is especially useful for `implies`, whose false-LHS cubes are vacuous
/// while its true-LHS/RHS cubes are nonvacuous.
static std::optional<BooleanMinimizationStats>
minimizeBooleanAlternatives(FixedSequenceAlternatives &alternatives) {
  if (alternatives.size() < 2)
    return std::nullopt;

  struct Group {
    size_t horizon = 0;
    bool vacuousSuccess = false;
    std::optional<bool> intrinsicEndStrong;
    bool hasIntrinsicEndStrength = false;
    bool currentTickConsequentStart = false;
    FixedSequenceAlternatives alternatives;
  };
  SmallVector<Group, 2> groups;
  auto literalCount = [](const FixedSequence &alternative) {
    size_t count = 0;
    for (const FixedSequenceAge &age : alternative.ages)
      count += age.predicates.size() + age.negatedPredicates.size() +
               age.caseGuards.size();
    return count;
  };

  BooleanMinimizationStats aggregate;
  aggregate.alternativesBefore = alternatives.size();
  for (const FixedSequence &alternative : alternatives) {
    if (alternative.ages.empty() || !alternative.firstMatchBoundaries.empty() ||
        llvm::any_of(alternative.ages, [](const FixedSequenceAge &age) {
          return !age.matchItems.empty();
        }))
      return std::nullopt;
    aggregate.literalsBefore += literalCount(alternative);
    Group *selected = nullptr;
    for (Group &group : groups) {
      if (group.horizon == alternative.ages.size() &&
          group.vacuousSuccess == alternative.vacuousSuccess &&
          group.intrinsicEndStrong == alternative.intrinsicEndStrong &&
          group.hasIntrinsicEndStrength ==
              alternative.hasIntrinsicEndStrength &&
          group.currentTickConsequentStart ==
              alternative.currentTickConsequentStart) {
        selected = &group;
        break;
      }
    }
    if (!selected) {
      groups.push_back({alternative.ages.size(),
                        alternative.vacuousSuccess,
                        alternative.intrinsicEndStrong,
                        alternative.hasIntrinsicEndStrength,
                        alternative.currentTickConsequentStart,
                        {}});
      selected = &groups.back();
    }
    selected->alternatives.push_back(alternative);
  }

  bool minimizedAnyGroup = false;
  FixedSequenceAlternatives minimized;
  minimized.reserve(alternatives.size());
  for (Group &group : groups) {
    if (std::optional<BooleanMinimizationStats> stats =
            minimizeUniformBooleanAlternatives(group.alternatives)) {
      minimizedAnyGroup = true;
      aggregate.solverQueries += stats->solverQueries;
      if (aggregate.backend.empty())
        aggregate.backend = stats->backend;
      else if (aggregate.backend != stats->backend)
        aggregate.backend = "mixed";
    }
    for (FixedSequence &alternative : group.alternatives) {
      aggregate.literalsAfter += literalCount(alternative);
      minimized.push_back(std::move(alternative));
    }
  }
  if (!minimizedAnyGroup)
    return std::nullopt;
  aggregate.alternativesAfter = minimized.size();
  alternatives = std::move(minimized);
  return aggregate;
}

/// Diagnose SVA forms that the bounded monitor compiler intentionally leaves
/// unsupported. Keep these messages tied to the semantic construct instead of
/// reporting the generic fixed-trace compilation failure: users need to know
/// whether a property is malformed, exceeds a bounded implementation limit,
/// or requires a temporal semantic that has not been implemented yet.
static bool diagnoseUnsupportedConcurrentFeature(Operation *operation,
                                                 bool nested = false) {
  if (auto binary = dyn_cast<semantic::SVBinaryAssertionExprOp>(operation);
      binary &&
      (binary.getOperatorKind() == semantic::SVAssertionBinaryOperator::Iff ||
       binary.getOperatorKind() ==
           semantic::SVAssertionBinaryOperator::Implies)) {
    emitError(getSemanticLocation(binary))
        << "SVA property operator '"
        << semantic::stringifySVAssertionBinaryOperator(
               binary.getOperatorKind())
        << "' currently requires one-cycle Boolean property operands without "
           "temporal strength, first_match, or match items, with at most 256 "
           "alternatives in each exact truth/vacuity class and in the emitted "
           "success union";
    return true;
  }

  bool diagnosed = false;
  operation->walk([&](Operation *current) -> WalkResult {
    auto diagnose = [&](const Twine &message) {
      emitError(getSemanticLocation(current)) << message;
      diagnosed = true;
      return WalkResult::interrupt();
    };

    auto diagnoseRepetition = [&](semantic::SVSequenceRepetitionKind kind,
                                  bool unbounded,
                                  std::optional<int64_t> minimum) {
      StringRef spelling;
      switch (kind) {
      case semantic::SVSequenceRepetitionKind::Consecutive:
        spelling = "[*]";
        break;
      case semantic::SVSequenceRepetitionKind::Nonconsecutive:
        spelling = "[=]";
        break;
      case semantic::SVSequenceRepetitionKind::GoTo:
        spelling = "[->]";
        break;
      }
      if (nested && (unbounded ||
                     kind != semantic::SVSequenceRepetitionKind::Consecutive)) {
        return diagnose(
            Twine("persistent sequence repetition ") + spelling +
            " does not yet compose with an implication antecedent or "
            "consequent");
      }
      if (unbounded) {
        return diagnose(
            Twine("unbounded sequence repetition ") + spelling +
            " currently requires a minimum no greater than 63 on one "
            "Boolean term, optionally preceded by a deterministic bounded "
            "prefix and followed by ##1 plus one Boolean term; minimum zero "
            "requires that ##1 Boolean continuation so no empty property "
            "endpoint remains");
      }
      if (kind == semantic::SVSequenceRepetitionKind::Nonconsecutive) {
        return diagnose(
            "nonconsecutive sequence repetition [=] currently requires a "
            "finite range no greater than 63 on one boolean term, "
            "optionally preceded by a deterministic bounded prefix and "
            "followed by ##1 plus one boolean term; minimum zero requires "
            "that continuation so no empty property endpoint remains");
      }
      if (kind == semantic::SVSequenceRepetitionKind::GoTo) {
        return diagnose(
            "goto sequence repetition [->] currently requires a finite range "
            "no greater than 63 on one boolean term, optionally preceded by "
            "a deterministic bounded prefix and followed by ##1 plus one "
            "boolean term; minimum zero requires that continuation so no "
            "empty property endpoint remains");
      }
      if (minimum && *minimum == 0)
        return diagnose(
            "empty consecutive repetition [*0...] currently requires "
            "positive-delay concatenation that eliminates every empty "
            "endpoint; standalone empty matches and ##0 empty fusion are "
            "not executable properties");
      return WalkResult::advance();
    };

    if (auto simple = dyn_cast<semantic::SVSimpleAssertionExprOp>(current);
        simple && simple.getHasRepetition()) {
      if (!simple.getRepetitionKind())
        return diagnose("sequence repetition is missing its repetition kind");
      bool repeatsFirstMatch = false;
      simple->walk([&](semantic::SVFirstMatchAssertionExprOp) {
        repeatsFirstMatch = true;
      });
      if (repeatsFirstMatch)
        return diagnose(
            "repetition of a sequence containing first_match is not "
            "executable yet; each repetition occurrence requires an "
            "independent priority scope");
      WalkResult result = diagnoseRepetition(*simple.getRepetitionKind(),
                                             simple.getRepetitionIsUnbounded(),
                                             simple.getRepetitionMin());
      if (result.wasInterrupted())
        return result;
    }
    if (auto matched = dyn_cast<semantic::SVSequenceWithMatchExprOp>(current);
        matched && matched.getHasRepetition()) {
      if (!matched.getRepetitionKind())
        return diagnose("sequence repetition is missing its repetition kind");
      bool repeatsFirstMatch = false;
      matched->walk([&](semantic::SVFirstMatchAssertionExprOp) {
        repeatsFirstMatch = true;
      });
      if (repeatsFirstMatch)
        return diagnose(
            "repetition of a sequence containing first_match is not "
            "executable yet; each repetition occurrence requires an "
            "independent priority scope");
      WalkResult result = diagnoseRepetition(*matched.getRepetitionKind(),
                                             matched.getRepetitionIsUnbounded(),
                                             matched.getRepetitionMin());
      if (result.wasInterrupted())
        return result;
    }
    if (auto concat = dyn_cast<semantic::SVSequenceConcatExprOp>(current)) {
      for (Attribute delayAttr : concat.getDelays()) {
        auto delay = dyn_cast<DictionaryAttr>(delayAttr);
        if (delay && delay.getAs<BoolAttr>("is_unbounded") &&
            delay.getAs<BoolAttr>("is_unbounded").getValue())
          return diagnose(
              "unbounded sequence delay ##[M:$] currently requires one "
              "final delay with M no greater than 63, a deterministic "
              "bounded prefix, and one Boolean terminal without locals or "
              "match items");
      }
    }
    if (auto first = dyn_cast<semantic::SVFirstMatchAssertionExprOp>(current)) {
      if (first.getMatchItemCount() != 0)
        return diagnose("bounded first_match does not yet support match items");
      bool persistent = false;
      first->walk([&](semantic::SVSimpleAssertionExprOp simple) {
        persistent |= simple.getHasRepetition() && simple.getRepetitionKind() &&
                      (*simple.getRepetitionKind() ==
                           semantic::SVSequenceRepetitionKind::Nonconsecutive ||
                       *simple.getRepetitionKind() ==
                           semantic::SVSequenceRepetitionKind::GoTo);
      });
      if (persistent)
        return diagnose(
            "first_match over persistent [->]/[=] repetition currently "
            "requires one direct outer scope without match items; that scope "
            "uses the aggregate monitor's property-level earliest-success "
            "semantics");
    }
    if (auto unary = dyn_cast<semantic::SVUnaryAssertionExprOp>(current)) {
      if (unary.getOperatorKind() == semantic::SVAssertionUnaryOperator::Not)
        return diagnose(
            "SVA property operator 'not' currently requires either a "
            "bounded one-cycle Boolean property operand whose exact "
            "truth/vacuity-class expansion has at most 256 alternatives and "
            "has no temporal strength, first_match, or match items, or one "
            "deterministic or bounded branching sequence that is multi-cycle "
            "or explicitly qualified by strong/weak, or a supported "
            "aggregate persistent "
            "property (final ##[M:$], positive persistent repetition, "
            "unbounded always/s_eventually, or Boolean until), or an "
            "implication/followed-by with one Boolean antecedent and a "
            "supported bounded or final-##[M:$] consequent");
      if (unary.getOperatorKind() ==
              semantic::SVAssertionUnaryOperator::NextTime ||
          unary.getOperatorKind() ==
              semantic::SVAssertionUnaryOperator::SNextTime)
        return diagnose(
            Twine("SVA property operator '") +
            semantic::stringifySVAssertionUnaryOperator(
                unary.getOperatorKind()) +
            "' currently requires one fixed nonnegative delay and a bounded "
            "operand within the 63-cycle horizon");
      if (unary.getOperatorKind() ==
              semantic::SVAssertionUnaryOperator::Always ||
          unary.getOperatorKind() ==
              semantic::SVAssertionUnaryOperator::SEventually)
        return diagnose(
            Twine("SVA property operator '") +
            semantic::stringifySVAssertionUnaryOperator(
                unary.getOperatorKind()) +
            "' currently requires its unbounded/no-range form over one "
            "deterministic one-cycle Boolean operand without locals or "
            "match items; an unbounded range minimum must be no greater "
            "than 63");
      if (unary.getOperatorKind() ==
              semantic::SVAssertionUnaryOperator::SAlways ||
          unary.getOperatorKind() ==
              semantic::SVAssertionUnaryOperator::Eventually)
        return diagnose(
            Twine("SVA property operator '") +
            semantic::stringifySVAssertionUnaryOperator(
                unary.getOperatorKind()) +
            "' currently requires an explicit finite nonnegative range and "
            "bounded branches without match items");
      return diagnose(
          Twine("SVA property operator '") +
          semantic::stringifySVAssertionUnaryOperator(unary.getOperatorKind()) +
          "' is not executable yet");
    }
    if (auto binary = dyn_cast<semantic::SVBinaryAssertionExprOp>(current)) {
      switch (binary.getOperatorKind()) {
      case semantic::SVAssertionBinaryOperator::And:
      case semantic::SVAssertionBinaryOperator::Or:
      case semantic::SVAssertionBinaryOperator::Intersect:
      case semantic::SVAssertionBinaryOperator::Throughout:
      case semantic::SVAssertionBinaryOperator::Within:
        break;
      case semantic::SVAssertionBinaryOperator::OverlappedImplication:
      case semantic::SVAssertionBinaryOperator::NonOverlappedImplication:
      case semantic::SVAssertionBinaryOperator::OverlappedFollowedBy:
      case semantic::SVAssertionBinaryOperator::NonOverlappedFollowedBy:
        if (nested || current != operation)
          return diagnose(
              "nested SVA implication/followed-by is not executable yet; "
              "bounded antecedent operators are currently supported only as "
              "the outermost property operator");
        break;
      case semantic::SVAssertionBinaryOperator::Iff:
      case semantic::SVAssertionBinaryOperator::Implies:
        return diagnose(
            Twine("SVA property operator '") +
            semantic::stringifySVAssertionBinaryOperator(
                binary.getOperatorKind()) +
            "' currently requires one-cycle Boolean property operands without "
            "temporal strength, first_match, or match items, with at most 256 "
            "alternatives in each exact truth/vacuity class and in the emitted "
            "success union");
      case semantic::SVAssertionBinaryOperator::Until:
      case semantic::SVAssertionBinaryOperator::SUntil:
      case semantic::SVAssertionBinaryOperator::UntilWith:
      case semantic::SVAssertionBinaryOperator::SUntilWith:
        return diagnose(
            Twine("SVA property operator '") +
            semantic::stringifySVAssertionBinaryOperator(
                binary.getOperatorKind()) +
            "' currently requires two deterministic one-cycle boolean "
            "operands without locals, match items, disable iff, or nested "
            "property composition");
      }
      return diagnose(Twine("SVA property operator '") +
                      semantic::stringifySVAssertionBinaryOperator(
                          binary.getOperatorKind()) +
                      "' is not executable yet");
    }
    if (auto strong = dyn_cast<semantic::SVStrongWeakAssertionExprOp>(current))
      return diagnose(
          Twine("SVA '") +
          semantic::stringifySVAssertionStrength(strong.getStrength()) +
          "' end-of-simulation qualification currently requires one "
          "outermost bounded sequence property without implication/"
          "followed-by, unsupported persistent operators, or "
          "cover-sequence per-match accounting");
    if (auto abort = dyn_cast<semantic::SVAbortAssertionExprOp>(current)) {
      std::string spelling =
          (Twine(abort.getIsSynchronous() ? "sync_" : "") +
           semantic::stringifySVAssertionAbortAction(abort.getAction()) + "_on")
              .str();
      return diagnose(Twine("SVA property operator '") + spelling +
                      "' currently requires one outermost abort around a "
                      "plain deterministic bounded property without locals, "
                      "match items, implication/followed-by, disable iff, "
                      "first_match, expect, or cover-sequence per-match "
                      "accounting");
    }
    if (isa<semantic::SVConditionalAssertionExprOp>(current))
      return diagnose(
          "conditional SVA properties currently require bounded branches "
          "without unsupported locals or temporal operators");
    if (isa<semantic::SVCaseAssertionExprOp>(current))
      return diagnose(
          "case SVA properties currently require ordinary case-equality "
          "labels and bounded branches without unsupported locals or "
          "temporal operators");
    if (isa<semantic::SVDisableIffAssertionExprOp>(current))
      return diagnose("nested disable iff is not executable yet; disable iff "
                      "is currently supported only at the outermost property");
    return WalkResult::advance();
  });
  return diagnosed;
}

static bool isDirectClock(Operation *operation) {
  auto event = dyn_cast_or_null<semantic::SVSignalEventControlOp>(operation);
  if (!event)
    return false;
  SmallVector<Operation *> children = getChildren(event);
  size_t expectedChildren = event.getHasIff() ? 2 : 1;
  if (children.size() != expectedChildren)
    return false;
  Operation *primary = children.front();
  bool declaredIff = primary->hasAttr(clockingEventHasIffAttrName) ||
                     primary->hasAttr("virtual_interface_clock_event_has_iff");
  if (declaredIff) {
    SmallVector<Operation *> clockingChildren = getChildren(primary);
    bool virtualClock =
        primary->hasAttr("virtual_interface_clocking_block_event");
    size_t expectedClockingChildren = virtualClock ? 3 : 2;
    if (clockingChildren.size() != expectedClockingChildren)
      return false;
    if (!virtualClock)
      primary = clockingChildren.front();
  }
  if (!isAddressableExpression(primary))
    return false;
  return primary->hasAttr("referenced_symbol") ||
         primary->hasAttr(clockingEventSymbolAttrName) ||
         children.front()->hasAttr("referenced_symbol") ||
         children.front()->hasAttr(clockingEventSymbolAttrName);
}

/// Return the substituted body of a nonrecursive assertion invocation. The
/// remaining children are the source actual/default and local-initializer
/// inventory retained for semantic tooling; they are deliberately not
/// evaluated by the monitor compiler.
static FailureOr<Operation *>
getExpandedAssertionBody(semantic::SVAssertionInstanceExpressionOp instance) {
  if (instance.getIsRecursiveProperty() || !instance.getHasExpandedBody())
    return failure();

  size_t initializedLocals = llvm::count_if(
      instance.getLocalVariableHasInitializer(),
      [](int64_t hasInitializer) { return hasInitializer != 0; });
  SmallVector<Operation *> children = getChildren(instance);
  size_t expectedChildren = 1 + instance.getArgumentCount() + initializedLocals;
  if (children.size() != expectedChildren)
    return failure();
  return children.front();
}

/// Return whether a supported one-cycle property can produce a vacuous result
/// of either truth value. This is deliberately a semantic traversal rather
/// than an operation walk: assertion invocations execute only their expanded
/// body, while retained actual/default and local-initializer children are
/// inventory. False-vacuous results matter even when the existing success-only
/// representation has no vacuous alternative to carry as a marker.
static bool mayHaveVacuousResult(Operation *operation) {
  if (auto instance =
          dyn_cast<semantic::SVAssertionInstanceExpressionOp>(operation)) {
    FailureOr<Operation *> body = getExpandedAssertionBody(instance);
    return failed(body) || mayHaveVacuousResult(*body);
  }

  if (auto simple = dyn_cast<semantic::SVSimpleAssertionExprOp>(operation)) {
    SmallVector<Operation *> children = getChildren(simple);
    if (!simple.getIsNull() && !simple.getHasRepetition() &&
        children.size() == 1 &&
        isa<semantic::SVAssertionInstanceExpressionOp>(children.front()))
      return mayHaveVacuousResult(children.front());
    return false;
  }

  if (auto conditional =
          dyn_cast<semantic::SVConditionalAssertionExprOp>(operation)) {
    SmallVector<Operation *> children = getChildren(conditional);
    size_t expectedChildren = conditional.getHasElse() ? 3 : 2;
    if (children.size() != expectedChildren)
      return true;
    return !conditional.getHasElse() || mayHaveVacuousResult(children[1]) ||
           mayHaveVacuousResult(children[2]);
  }

  if (auto caseProperty =
          dyn_cast<semantic::SVCaseAssertionExprOp>(operation)) {
    SmallVector<Operation *> children = getChildren(caseProperty);
    if (children.empty())
      return true;
    size_t childIndex = 1;
    for (Attribute sizeAttr : caseProperty.getItemGroupSizes()) {
      auto size = dyn_cast<IntegerAttr>(sizeAttr);
      if (!size || size.getInt() <= 0)
        return true;
      size_t labelCount = static_cast<size_t>(size.getInt());
      if (childIndex + labelCount >= children.size())
        return true;
      childIndex += labelCount;
      if (mayHaveVacuousResult(children[childIndex++]))
        return true;
    }
    if (!caseProperty.getHasDefault())
      return true;
    return childIndex >= children.size() ||
           mayHaveVacuousResult(children[childIndex]);
  }

  if (auto unary = dyn_cast<semantic::SVUnaryAssertionExprOp>(operation)) {
    if (unary.getOperatorKind() != semantic::SVAssertionUnaryOperator::Not)
      return false;
    SmallVector<Operation *> children = getChildren(unary);
    return children.size() != 1 || mayHaveVacuousResult(children.front());
  }

  auto binary = dyn_cast<semantic::SVBinaryAssertionExprOp>(operation);
  if (!binary)
    return false;
  SmallVector<Operation *> operands = getChildren(binary);
  if (operands.size() != 2)
    return true;
  bool lhs = mayHaveVacuousResult(operands.front());
  bool rhs = mayHaveVacuousResult(operands.back());
  switch (binary.getOperatorKind()) {
  case semantic::SVAssertionBinaryOperator::Implies:
    // A false antecedent makes `implies` vacuously true even when both
    // operands are otherwise always nonvacuous.
    return true;
  case semantic::SVAssertionBinaryOperator::And:
  case semantic::SVAssertionBinaryOperator::Or:
  case semantic::SVAssertionBinaryOperator::Iff:
    // These results are vacuous only when both operand evaluations are.
    return lhs && rhs;
  default:
    return false;
  }
}

static FailureOr<FixedSequence> compileFixedSequence(Operation *operation) {
  if (auto instance =
          dyn_cast<semantic::SVAssertionInstanceExpressionOp>(operation)) {
    FailureOr<Operation *> body = getExpandedAssertionBody(instance);
    if (failed(body))
      return failure();
    return compileFixedSequence(*body);
  }

  if (auto simple = dyn_cast<semantic::SVSimpleAssertionExprOp>(operation)) {
    SmallVector<Operation *> children = getChildren(simple);
    // IEEE 1800-2017 16.7: a single Boolean expression matches at a clock tick
    // provided the expression evaluates to true there. A constant-false
    // expression is therefore an ordinary sequence that never matches, not an
    // unsupported form, so compile its predicate like any other Boolean.
    if (children.size() != 1)
      return failure();
    uint64_t repetitions = 1;
    if (simple.getHasRepetition()) {
      if (simple.getRepetitionKind() !=
              semantic::SVSequenceRepetitionKind::Consecutive ||
          simple.getRepetitionIsUnbounded() || !simple.getRepetitionMin() ||
          !simple.getRepetitionMax() ||
          *simple.getRepetitionMin() != *simple.getRepetitionMax())
        return failure();
      if (*simple.getRepetitionMin() == 0) {
        FixedSequence empty;
        empty.emptyMatch = true;
        return empty;
      }
      repetitions = static_cast<uint64_t>(*simple.getRepetitionMin());
    }
    FixedSequence nested;
    if (isa<semantic::SVAssertionInstanceExpressionOp>(children.front())) {
      FailureOr<FixedSequence> compiled =
          compileFixedSequence(children.front());
      if (failed(compiled))
        return failure();
      nested = std::move(*compiled);
    } else {
      nested.ages.resize(1);
      if (Operation *operand = getTwoStateLogicalNotOperand(children.front()))
        nested.ages.front().negatedPredicates.push_back(operand);
      else
        nested.ages.front().predicates.push_back(children.front());
    }
    if (nested.emptyMatch)
      return nested;
    if (nested.ages.empty() || repetitions > 63 / nested.ages.size())
      return failure();
    FixedSequence result;
    result.ages.reserve(repetitions * nested.ages.size());
    for (uint64_t index = 0; index < repetitions; ++index)
      llvm::append_range(result.ages, nested.ages);
    result.intrinsicEndStrong = nested.intrinsicEndStrong;
    result.hasIntrinsicEndStrength = nested.hasIntrinsicEndStrength;
    return result;
  }

  if (auto concat = dyn_cast<semantic::SVSequenceConcatExprOp>(operation)) {
    SmallVector<Operation *> children = getChildren(concat);
    ArrayAttr delays = concat.getDelays();
    if (children.empty() || delays.size() != children.size())
      return failure();
    FixedSequence result;
    for (auto [index, child] : llvm::enumerate(children)) {
      auto delay = dyn_cast<DictionaryAttr>(delays[index]);
      auto minimum = delay ? delay.getAs<IntegerAttr>("min") : IntegerAttr{};
      auto maximum = delay ? delay.getAs<IntegerAttr>("max") : IntegerAttr{};
      auto unbounded =
          delay ? delay.getAs<BoolAttr>("is_unbounded") : BoolAttr{};
      if (!minimum || !maximum || !unbounded || unbounded.getValue() ||
          minimum.getInt() < 0 || minimum.getInt() != maximum.getInt())
        return failure();
      FailureOr<FixedSequence> nested = compileFixedSequence(child);
      if (failed(nested) ||
          failed(appendFixedSequence(result, *nested,
                                     static_cast<uint64_t>(minimum.getInt()))))
        return failure();
    }
    return result;
  }

  if (auto matched = dyn_cast<semantic::SVSequenceWithMatchExprOp>(operation)) {
    SmallVector<Operation *> children = getChildren(matched);
    if (matched.getHasRepetition() || children.empty() ||
        children.size() != 1 + matched.getMatchItemCount())
      return failure();
    FailureOr<FixedSequence> nested = compileFixedSequence(children.front());
    if (failed(nested) || nested->ages.empty())
      return failure();
    llvm::append_range(nested->ages.back().matchItems,
                       ArrayRef<Operation *>(children).drop_front());
    return nested;
  }

  if (auto unary = dyn_cast<semantic::SVUnaryAssertionExprOp>(operation)) {
    SmallVector<Operation *> children = getChildren(unary);
    if (unary.getOperatorKind() != semantic::SVAssertionUnaryOperator::Not ||
        unary.getHasRange() || children.size() != 1)
      return failure();
    FailureOr<FixedSequence> nested = compileFixedSequence(children.front());
    if (failed(nested) || !isSingleBooleanAge(*nested))
      return failure();
    return negateSingleBooleanSequence(std::move(*nested));
  }

  return failure();
}

/// Recognize the high-frequency Boolean forms of `until`, `s_until`,
/// `until_with`, and `s_until_with`. General temporal operands need correlated
/// per-attempt state and are intentionally diagnosed rather than silently
/// approximated by this aggregate monitor.
static FailureOr<PersistentUntilProperty>
compilePersistentUntil(Operation *operation) {
  auto binary = dyn_cast<semantic::SVBinaryAssertionExprOp>(operation);
  if (!binary)
    return failure();
  switch (binary.getOperatorKind()) {
  case semantic::SVAssertionBinaryOperator::Until:
  case semantic::SVAssertionBinaryOperator::SUntil:
  case semantic::SVAssertionBinaryOperator::UntilWith:
  case semantic::SVAssertionBinaryOperator::SUntilWith:
    break;
  default:
    return failure();
  }

  SmallVector<Operation *> children = getChildren(binary);
  if (children.size() != 2)
    return failure();
  FailureOr<FixedSequence> left = compileFixedSequence(children.front());
  FailureOr<FixedSequence> right = compileFixedSequence(children.back());
  if (failed(left) || failed(right) || !isSingleBooleanAge(*left) ||
      !isSingleBooleanAge(*right) || left->vacuousSuccess ||
      right->vacuousSuccess)
    return failure();

  PersistentUntilProperty result;
  result.left = std::move(left->ages.front());
  result.right = std::move(right->ages.front());
  result.kind = binary.getOperatorKind();
  result.inclusive =
      result.kind == semantic::SVAssertionBinaryOperator::UntilWith ||
      result.kind == semantic::SVAssertionBinaryOperator::SUntilWith;
  result.strong =
      result.kind == semantic::SVAssertionBinaryOperator::SUntil ||
      result.kind == semantic::SVAssertionBinaryOperator::SUntilWith;
  return result;
}

/// Recognize the LRM's common genuinely unbounded unary forms:
///
///   always property_expr
///   always [M:$] property_expr
///   s_eventually property_expr
///   s_eventually [M:$] property_expr
///
/// Weak eventually is required to have a bounded range, and strong always is
/// required to have a bounded range, so those remain in the fixed compiler.
static FailureOr<PersistentUnaryProperty>
compilePersistentUnary(Operation *operation) {
  auto unary = dyn_cast<semantic::SVUnaryAssertionExprOp>(operation);
  if (!unary)
    return failure();
  bool always =
      unary.getOperatorKind() == semantic::SVAssertionUnaryOperator::Always;
  bool eventually = unary.getOperatorKind() ==
                    semantic::SVAssertionUnaryOperator::SEventually;
  if (!always && !eventually)
    return failure();

  uint64_t minimum = 0;
  if (unary.getHasRange()) {
    if (!unary.getRangeIsUnbounded() || !unary.getRangeMin() ||
        *unary.getRangeMin() > 63)
      return failure();
    minimum = *unary.getRangeMin();
  }

  SmallVector<Operation *> children = getChildren(unary);
  if (children.size() != 1)
    return failure();
  FailureOr<FixedSequence> operand = compileFixedSequence(children.front());
  if (failed(operand) || !isSingleBooleanAge(*operand) ||
      operand->vacuousSuccess)
    return failure();

  PersistentUnaryProperty result;
  result.operand = std::move(operand->ages.front());
  result.kind = unary.getOperatorKind();
  result.minimum = minimum;
  result.eventually = eventually;
  return result;
}

/// Recognize one final finite-but-unbounded delay without enumerating its
/// infinite endpoint set:
///
///   deterministic-bounded-prefix ##[M:$] boolean
///   ##[M:$] boolean
///
/// The prefix stays within the ordinary 63-cycle representation and M uses a
/// 63-bit delay queue. Older live attempts are observationally equivalent and
/// merge into one count until the terminal becomes true.
static FailureOr<PersistentDelaySequence>
compilePersistentDelay(Operation *operation) {
  auto concat = dyn_cast<semantic::SVSequenceConcatExprOp>(operation);
  if (!concat)
    return failure();
  SmallVector<Operation *> children = getChildren(concat);
  ArrayAttr delays = concat.getDelays();
  if (children.empty() || delays.size() != children.size())
    return failure();

  size_t unboundedIndex = children.size();
  uint64_t minimum = 0;
  for (auto [index, delayAttr] : llvm::enumerate(delays)) {
    auto delay = dyn_cast<DictionaryAttr>(delayAttr);
    auto isUnbounded =
        delay ? delay.getAs<BoolAttr>("is_unbounded") : BoolAttr{};
    auto lower = delay ? delay.getAs<IntegerAttr>("min") : IntegerAttr{};
    if (!delay || !isUnbounded || !lower || lower.getInt() < 0)
      return failure();
    if (!isUnbounded.getValue())
      continue;
    if (unboundedIndex != children.size())
      return failure();
    unboundedIndex = index;
    minimum = static_cast<uint64_t>(lower.getInt());
  }
  if (unboundedIndex + 1 != children.size() || minimum > 63)
    return failure();

  PersistentDelaySequence result;
  result.minimum = minimum;
  if (unboundedIndex == 0) {
    // A leading delay has an implicit true sequence at the attempt clock.
    result.prefix.ages.resize(1);
  } else {
    for (size_t index = 0; index < unboundedIndex; ++index) {
      auto delay = dyn_cast<DictionaryAttr>(delays[index]);
      auto lower = delay ? delay.getAs<IntegerAttr>("min") : IntegerAttr{};
      auto upper = delay ? delay.getAs<IntegerAttr>("max") : IntegerAttr{};
      auto isUnbounded =
          delay ? delay.getAs<BoolAttr>("is_unbounded") : BoolAttr{};
      if (!lower || !upper || !isUnbounded || isUnbounded.getValue() ||
          lower.getInt() < 0 || lower.getInt() != upper.getInt())
        return failure();
      FailureOr<FixedSequence> prefix = compileFixedSequence(children[index]);
      if (failed(prefix) || prefix->emptyMatch || prefix->vacuousSuccess ||
          !prefix->firstMatchBoundaries.empty() ||
          llvm::any_of(prefix->ages,
                       [](const FixedSequenceAge &age) {
                         return !age.matchItems.empty() ||
                                !age.caseGuards.empty();
                       }) ||
          failed(appendFixedSequence(result.prefix, *prefix,
                                     static_cast<uint64_t>(lower.getInt()))))
        return failure();
    }
  }
  if (result.prefix.ages.empty() || result.prefix.ages.size() > 63)
    return failure();

  FailureOr<FixedSequence> terminal =
      compileFixedSequence(children[unboundedIndex]);
  if (failed(terminal) || !isSingleBooleanAge(*terminal) ||
      terminal->vacuousSuccess)
    return failure();
  result.terminal = std::move(terminal->ages.front());
  return result;
}

/// Compile the common LRM multi-clock handoff form into a short sequence of
/// independently clocked stages. Exact ##0 and ##1 delays are retained at
/// every boundary. Adjacent ##0 stages on the same frozen clock denote the
/// same occurrence and are fused here; cross-clock ##0 stages remain separate
/// so the aggregate coordinator can require their bits in one exact cohort.
/// Wider/ranged delays and empty matches deliberately remain in the general
/// maximal-subsequence residual.
static FailureOr<MultiClockSequence>
compileMultiClockSequence(Operation *operation, Operation *inheritedClock) {
  if (auto instance =
          dyn_cast<semantic::SVAssertionInstanceExpressionOp>(operation)) {
    FailureOr<Operation *> body = getExpandedAssertionBody(instance);
    if (failed(body))
      return failure();
    return compileMultiClockSequence(*body, inheritedClock);
  }

  if (auto clocking =
          dyn_cast<semantic::SVClockingAssertionExprOp>(operation)) {
    SmallVector<Operation *> children = getChildren(clocking);
    if (children.size() != 2)
      return failure();
    Operation *clock = children.front();
    FailureOr<MultiClockSequence> nested =
        compileMultiClockSequence(children.back(), clock);
    if (failed(nested))
      return failure();
    nested->changesClock |=
        inheritedClock && !areEquivalentDirectClocks(inheritedClock, clock);
    return nested;
  }

  if (auto simple = dyn_cast<semantic::SVSimpleAssertionExprOp>(operation)) {
    SmallVector<Operation *> children = getChildren(simple);
    if (!inheritedClock || simple.getIsNull() || simple.getHasRepetition() ||
        children.size() != 1)
      return failure();
    if (isa<semantic::SVAssertionInstanceExpressionOp>(children.front()))
      return compileMultiClockSequence(children.front(), inheritedClock);
    MultiClockSequence result;
    result.stages.push_back({inheritedClock, {children.front()}, 0, false, {}});
    return result;
  }

  if (auto matched = dyn_cast<semantic::SVSequenceWithMatchExprOp>(operation)) {
    SmallVector<Operation *> children = getChildren(matched);
    if (matched.getHasRepetition() || children.empty() ||
        children.size() != 1 + matched.getMatchItemCount())
      return failure();
    FailureOr<MultiClockSequence> nested =
        compileMultiClockSequence(children.front(), inheritedClock);
    if (failed(nested) || nested->implication)
      return failure();
    llvm::append_range(nested->stages.back().matchItems,
                       ArrayRef<Operation *>(children).drop_front());
    return nested;
  }

  if (auto binary = dyn_cast<semantic::SVBinaryAssertionExprOp>(operation)) {
    // IEEE 1800-2023 16.13.2: the consequent of a multiclocked overlapped
    // implication starts at the nearest tick of its clock at or after the
    // antecedent's end point; for |=>, at the nearest strictly later tick.
    // An antecedent that does not match succeeds vacuously.
    bool overlapped =
        binary.getOperatorKind() ==
        semantic::SVAssertionBinaryOperator::OverlappedImplication;
    if (overlapped ||
        binary.getOperatorKind() ==
            semantic::SVAssertionBinaryOperator::NonOverlappedImplication) {
      SmallVector<Operation *> children = getChildren(binary);
      if (children.size() != 2)
        return failure();
      FailureOr<MultiClockSequence> antecedent =
          compileMultiClockSequence(children.front(), inheritedClock);
      if (failed(antecedent) || antecedent->implication)
        return failure();
      FailureOr<MultiClockSequence> consequent = compileMultiClockSequence(
          children.back(), antecedent->stages.back().clock);
      if (failed(consequent) && !overlapped) {
        auto conjunction = dyn_cast_or_null<semantic::SVBinaryAssertionExprOp>(
            unwrapAssertionInstance(children.back()));
        if (!conjunction || conjunction.getOperatorKind() !=
                                semantic::SVAssertionBinaryOperator::And)
          return failure();
        auto operands = getChildren(conjunction);
        // This coordinator joins exactly two terminal property operands.
        if (operands.size() != 2)
          return failure();
        MultiClockSequence joined;
        for (Operation *operand : operands) {
          FailureOr<MultiClockSequence> branch = compileMultiClockSequence(
              operand, antecedent->stages.back().clock);
          if (failed(branch) || branch->implication ||
              branch->stages.size() != 1 || branch->stages.front().delay != 0)
            return failure();
          joined.changesClock |= branch->changesClock;
          joined.stages.push_back(std::move(branch->stages.front()));
        }
        joined.changesClock |= !areEquivalentDirectClocks(
            joined.stages.front().clock, joined.stages.back().clock);
        if (!joined.changesClock)
          return failure();
        joined.terminalConjunction = 0;
        consequent = std::move(joined);
      }
      if (failed(consequent) || consequent->implication ||
          consequent->stages.front().delay != 0)
        return failure();
      for (MultiClockSequenceStage &stage : antecedent->stages)
        stage.antecedent = true;
      consequent->stages.front().delay =
          overlapped ? MultiClockSequenceStage::kAtOrAfterTick : 1;
      antecedent->changesClock |=
          consequent->changesClock ||
          !areEquivalentDirectClocks(antecedent->stages.back().clock,
                                     consequent->stages.front().clock);
      if (consequent->terminalConjunction)
        antecedent->terminalConjunction = antecedent->stages.size();
      llvm::append_range(antecedent->stages, consequent->stages);
      antecedent->implication = true;
      return antecedent;
    }
    if (binary.getOperatorKind() != semantic::SVAssertionBinaryOperator::And &&
        binary.getOperatorKind() !=
            semantic::SVAssertionBinaryOperator::Intersect)
      return failure();
    SmallVector<Operation *> children = getChildren(binary);
    if (children.size() != 2)
      return failure();
    FailureOr<MultiClockSequence> lhs =
        compileMultiClockSequence(children.front(), inheritedClock);
    FailureOr<MultiClockSequence> rhs =
        compileMultiClockSequence(children.back(), inheritedClock);
    if (failed(lhs) || failed(rhs) || lhs->implication || rhs->implication ||
        lhs->stages.size() != rhs->stages.size())
      return failure();
    for (auto &&[left, right] : llvm::zip_equal(lhs->stages, rhs->stages)) {
      if (left.delay != right.delay || !left.matchItems.empty() ||
          !right.matchItems.empty() ||
          !areEquivalentDirectClocks(left.clock, right.clock))
        return failure();
      llvm::append_range(left.predicates, right.predicates);
    }
    lhs->changesClock |= rhs->changesClock;
    lhs->hasLeadingDelay |= rhs->hasLeadingDelay;
    return lhs;
  }

  auto concat = dyn_cast<semantic::SVSequenceConcatExprOp>(operation);
  if (!concat || !inheritedClock)
    return failure();
  SmallVector<Operation *> children = getChildren(concat);
  ArrayAttr delays = concat.getDelays();
  if (children.empty() || delays.size() != children.size())
    return failure();

  MultiClockSequence result;
  for (auto [index, child] : llvm::enumerate(children)) {
    auto delay = dyn_cast<DictionaryAttr>(delays[index]);
    auto minimum = delay ? delay.getAs<IntegerAttr>("min") : IntegerAttr{};
    auto maximum = delay ? delay.getAs<IntegerAttr>("max") : IntegerAttr{};
    auto unbounded = delay ? delay.getAs<BoolAttr>("is_unbounded") : BoolAttr{};
    if (!minimum || !maximum || !unbounded || unbounded.getValue() ||
        minimum.getInt() != maximum.getInt() || minimum.getInt() < 0 ||
        minimum.getInt() > 1)
      return failure();
    FailureOr<MultiClockSequence> nested =
        compileMultiClockSequence(child, inheritedClock);
    if (failed(nested) || nested->implication || nested->stages.empty())
      return failure();
    uint64_t combinedDelay =
        static_cast<uint64_t>(minimum.getInt()) + nested->stages.front().delay;
    if (combinedDelay > 1)
      return failure();
    nested->stages.front().delay = combinedDelay;
    result.changesClock |= nested->changesClock;
    for (MultiClockSequenceStage &stage : nested->stages) {
      Operation *previousClock =
          result.stages.empty() ? inheritedClock : result.stages.back().clock;
      result.changesClock |=
          !areEquivalentDirectClocks(previousClock, stage.clock);
      bool sameClock =
          !result.stages.empty() &&
          areEquivalentDirectClocks(result.stages.back().clock, stage.clock);
      if (sameClock && stage.delay == 0 &&
          result.stages.back().matchItems.empty()) {
        llvm::append_range(result.stages.back().predicates, stage.predicates);
        result.stages.back().matchItems = std::move(stage.matchItems);
        continue;
      }
      // IEEE 1800-2023 16.13.1: ##0 into a different clock moves to the
      // nearest possibly overlapping tick of that clock, so it does not move
      // when the clocks tick together and otherwise behaves as ##1. That is
      // the same handoff an overlapped implication makes.
      if (!result.stages.empty() && !sameClock && stage.delay == 0)
        stage.delay = MultiClockSequenceStage::kAtOrAfterTick;
      result.stages.push_back(std::move(stage));
    }
  }
  if (result.stages.empty())
    return failure();
  result.hasLeadingDelay = result.stages.front().delay == 1;
  return result;
}

static LogicalResult appendFixedSequence(FixedSequence &result,
                                         const FixedSequence &nested,
                                         uint64_t offset) {
  if (nested.emptyMatch) {
    if (!nested.ages.empty() || !nested.firstMatchBoundaries.empty() ||
        nested.vacuousSuccess)
      return failure();
    if (result.emptyMatch || (result.ages.empty() && offset != 0))
      return failure();
    if (result.ages.empty()) {
      result.emptyMatch = true;
      return success();
    }
    // (seq ##n empty), n>0, is (seq ##(n-1) true). An empty ##0
    // fusion never matches and remains outside the executable property subset.
    if (offset == 0 ||
        result.ages.size() + offset - 1 > kMaxBoundedMonitorCycles)
      return failure();
    result.ages.resize(result.ages.size() + offset - 1);
    return success();
  }
  if (nested.ages.empty())
    return failure();
  if (result.emptyMatch) {
    // (empty ##n seq), n>0, is (##(n-1) seq).
    if (offset == 0)
      return failure();
    result = FixedSequence{};
    return appendFixedSequence(result, nested, offset - 1);
  }
  if (result.ages.empty())
    result.ages.resize(1);
  if (offset == 0 && !result.ages.back().matchItems.empty())
    return failure();
  uint64_t start = result.ages.size() - 1 + offset;
  uint64_t required = start + nested.ages.size();
  if (required > kMaxBoundedMonitorCycles)
    return failure();
  result.ages.resize(std::max<uint64_t>(result.ages.size(), required));
  for (auto [age, nestedAge] : llvm::enumerate(nested.ages)) {
    llvm::append_range(result.ages[start + age].predicates,
                       nestedAge.predicates);
    llvm::append_range(result.ages[start + age].negatedPredicates,
                       nestedAge.negatedPredicates);
    llvm::append_range(result.ages[start + age].caseGuards,
                       nestedAge.caseGuards);
    llvm::append_range(result.ages[start + age].matchItems,
                       nestedAge.matchItems);
  }
  for (FirstMatchBoundary boundary : nested.firstMatchBoundaries) {
    boundary.age += start;
    result.firstMatchBoundaries.push_back(boundary);
  }
  result.vacuousSuccess |= nested.vacuousSuccess;
  result.hasIntrinsicEndStrength |= nested.hasIntrinsicEndStrength;
  if (nested.intrinsicEndStrong) {
    if (result.intrinsicEndStrong &&
        result.intrinsicEndStrong != nested.intrinsicEndStrong)
      return failure();
    result.intrinsicEndStrong = nested.intrinsicEndStrong;
  }
  return success();
}

/// IEEE 1800-2023 16.9.2.1: `(empty ##0 seq)` and `(seq ##0 empty)` do not
/// result in a match. Appending `nested` to `result` at `offset` is such a
/// fusion when exactly one of them is the empty match and the delay is zero.
static bool isNeverMatchingEmptyFusion(const FixedSequence &result,
                                       const FixedSequence &nested,
                                       uint64_t offset) {
  if (offset != 0)
    return false;
  if (nested.emptyMatch)
    return !result.emptyMatch && !result.ages.empty();
  return result.emptyMatch && !nested.ages.empty();
}

/// Give every first_match scope in `sequence` a deterministic identity for
/// one Cartesian activation. Alternatives belonging to the same activation
/// receive the same component, while a ranged prefix or placement receives a
/// different component. The source operation keeps unrelated composition
/// sites disjoint.
static void qualifyFirstMatchGroups(FixedSequence &sequence, Operation *owner,
                                    uint64_t activation) {
  for (FirstMatchBoundary &boundary : sequence.firstMatchBoundaries)
    boundary.groupPath.push_back({owner, activation});
}

/// Conjoin a bounded trace at an absolute clock age. This is used for finite
/// `always` ranges, where one property attempt starts at every age in the
/// range and all of those attempts must succeed. Unlike concatenation, the
/// insertion age is independent of the current endpoint.
static LogicalResult mergeFixedSequenceAt(FixedSequence &result,
                                          const FixedSequence &nested,
                                          uint64_t start) {
  if (nested.ages.empty() ||
      start + nested.ages.size() > kMaxBoundedMonitorCycles ||
      nested.vacuousSuccess)
    return failure();
  result.ages.resize(
      std::max<uint64_t>(result.ages.size(), start + nested.ages.size()));
  for (auto [age, nestedAge] : llvm::enumerate(nested.ages)) {
    if (!nestedAge.matchItems.empty())
      return failure();
    llvm::append_range(result.ages[start + age].predicates,
                       nestedAge.predicates);
    llvm::append_range(result.ages[start + age].negatedPredicates,
                       nestedAge.negatedPredicates);
    llvm::append_range(result.ages[start + age].caseGuards,
                       nestedAge.caseGuards);
  }
  for (FirstMatchBoundary boundary : nested.firstMatchBoundaries) {
    boundary.age += start;
    result.firstMatchBoundaries.push_back(std::move(boundary));
  }
  result.hasIntrinsicEndStrength |= nested.hasIntrinsicEndStrength;
  if (nested.intrinsicEndStrong) {
    if (result.intrinsicEndStrong &&
        result.intrinsicEndStrong != nested.intrinsicEndStrong)
      return failure();
    result.intrinsicEndStrong = nested.intrinsicEndStrong;
  }
  return success();
}

/// Recognize the high-frequency persistent repetition forms without expanding
/// their unbounded inter-occurrence waits into a finite horizon:
///
///   fixed-prefix ##N boolean[*M:$]  [##1 boolean]
///   fixed-prefix ##N boolean[->M:N] [##1 boolean]
///   fixed-prefix ##N boolean[=M:N]  [##1 boolean]
///
/// The goto/nonconsecutive upper bound may also be `$`. An unbounded DFA
/// saturates its occurrence count at M: once the lower bound is met, larger
/// counts have identical future behavior. Consecutive repetition uses the
/// same saturation for its eligible run. This keeps runtime state O(M).
///
/// The generated monitor below keeps aggregate token counts per DFA state, so
/// runtime memory is bounded by N rather than by the number or age of live
/// attempts. Locals, match items, branching terms, and longer continuations
/// require per-token data/correlation and remain deliberately outside this
/// compact representation.
static FailureOr<PersistentRepetitionSequence>
compilePersistentRepetition(Operation *operation) {
  SmallVector<Operation *> children;
  ArrayAttr delays;
  if (auto concat = dyn_cast<semantic::SVSequenceConcatExprOp>(operation)) {
    children = getChildren(concat);
    delays = concat.getDelays();
    if (children.empty() || delays.size() != children.size())
      return failure();
  } else {
    children.push_back(operation);
  }

  auto getFixedDelay = [&](size_t index) -> std::optional<uint64_t> {
    if (!delays)
      return index == 0 ? std::optional<uint64_t>(0) : std::nullopt;
    auto delay = dyn_cast<DictionaryAttr>(delays[index]);
    auto minimum = delay ? delay.getAs<IntegerAttr>("min") : IntegerAttr{};
    auto maximum = delay ? delay.getAs<IntegerAttr>("max") : IntegerAttr{};
    auto unbounded = delay ? delay.getAs<BoolAttr>("is_unbounded") : BoolAttr{};
    if (!minimum || !maximum || !unbounded || unbounded.getValue() ||
        minimum.getInt() < 0 || minimum.getInt() != maximum.getInt())
      return std::nullopt;
    return static_cast<uint64_t>(minimum.getInt());
  };

  size_t repetitionIndex = children.size();
  semantic::SVSimpleAssertionExprOp repetition;
  for (auto [index, child] : llvm::enumerate(children)) {
    auto simple = dyn_cast<semantic::SVSimpleAssertionExprOp>(child);
    if (!simple || !simple.getHasRepetition() || !simple.getRepetitionKind())
      continue;
    bool persistentKind =
        simple.getRepetitionIsUnbounded() ||
        *simple.getRepetitionKind() ==
            semantic::SVSequenceRepetitionKind::Nonconsecutive ||
        *simple.getRepetitionKind() == semantic::SVSequenceRepetitionKind::GoTo;
    if (!persistentKind)
      continue;
    if (repetition)
      return failure();
    repetition = simple;
    repetitionIndex = index;
  }
  if (!repetition || !repetition.getRepetitionMin() ||
      *repetition.getRepetitionMin() > 63)
    return failure();

  bool unbounded = repetition.getRepetitionIsUnbounded();
  if (!unbounded &&
      (!repetition.getRepetitionMax() ||
       *repetition.getRepetitionMax() < *repetition.getRepetitionMin() ||
       *repetition.getRepetitionMax() > 63))
    return failure();

  PersistentRepetitionSequence result;
  result.kind = *repetition.getRepetitionKind();
  result.minimum = static_cast<uint64_t>(*repetition.getRepetitionMin());
  result.unbounded = unbounded;
  result.maximum = unbounded
                       ? result.minimum
                       : static_cast<uint64_t>(*repetition.getRepetitionMax());

  SmallVector<Operation *> repeatedChildren = getChildren(repetition);
  if (repeatedChildren.size() != 1)
    return failure();
  if (isa<semantic::SVAssertionInstanceExpressionOp>(
          repeatedChildren.front())) {
    FailureOr<FixedSequence> nested =
        compileFixedSequence(repeatedChildren.front());
    if (failed(nested) || !isSingleBooleanAge(*nested))
      return failure();
    result.term = nested->ages.front();
  } else {
    result.term.predicates.push_back(repeatedChildren.front());
  }

  for (size_t index = 0; index < repetitionIndex; ++index) {
    std::optional<uint64_t> delay = getFixedDelay(index);
    FailureOr<FixedSequence> prefix = compileFixedSequence(children[index]);
    if (!delay || failed(prefix) || prefix->ages.empty() ||
        llvm::any_of(prefix->ages,
                     [](const FixedSequenceAge &age) {
                       return !age.matchItems.empty();
                     }) ||
        failed(appendFixedSequence(result.entry, *prefix, *delay)))
      return failure();
  }

  std::optional<uint64_t> repetitionDelay = getFixedDelay(repetitionIndex);
  FixedSequence entryPoint;
  entryPoint.ages.resize(1);
  if (!repetitionDelay ||
      failed(appendFixedSequence(result.entry, entryPoint, *repetitionDelay)))
    return failure();

  // A zero-minimum repetition by itself admits an empty match and therefore
  // cannot be used as a sequential property (IEEE 1800-2017 16.12.2 and
  // 16.12.22). A ##1 Boolean continuation eliminates that empty property
  // endpoint; its zero-occurrence case is evaluated from the saturated
  // terminal-eligible state on the repetition entry clock.
  if (repetitionIndex + 1 == children.size()) {
    if (result.minimum == 0)
      return failure();
    return result;
  }
  if (repetitionIndex + 2 != children.size())
    return failure();
  std::optional<uint64_t> terminalDelay = getFixedDelay(repetitionIndex + 1);
  FailureOr<FixedSequence> terminal =
      compileFixedSequence(children[repetitionIndex + 1]);
  if (!terminalDelay || *terminalDelay != 1 || failed(terminal) ||
      !isSingleBooleanAge(*terminal))
    return failure();
  result.terminal = terminal->ages.front();
  result.hasTerminal = true;
  return result;
}

/// Compile the bounded branching sequence forms into a finite set of exact
/// traces. The runtime monitor below shares sampled predicate values and keeps
/// one compact attempt-age word per trace. This deliberately caps expansion:
/// it is a compile-time representation for small static SVA ranges, not a
/// general temporal interpreter.
static FailureOr<FixedSequenceAlternatives>
compileFixedSequenceAlternatives(Operation *operation,
                                 Operation *resolvedClock = nullptr) {
  if (FailureOr<FixedSequence> exact = compileFixedSequence(operation);
      succeeded(exact))
    return FixedSequenceAlternatives{std::move(*exact)};

  if (auto instance =
          dyn_cast<semantic::SVAssertionInstanceExpressionOp>(operation)) {
    FailureOr<Operation *> body = getExpandedAssertionBody(instance);
    if (failed(body))
      return failure();
    FailureOr<FixedSequenceAlternatives> nested =
        compileFixedSequenceAlternatives(*body, resolvedClock);
    if (failed(nested))
      return failure();
    for (FixedSequence &alternative : *nested)
      for (FirstMatchBoundary &boundary : alternative.firstMatchBoundaries)
        boundary.groupPath.push_back({instance.getOperation(), 0});
    return nested;
  }

  if (auto first = dyn_cast<semantic::SVFirstMatchAssertionExprOp>(operation)) {
    SmallVector<Operation *> children = getChildren(first);
    if (first.getMatchItemCount() != 0 || children.size() != 1)
      return failure();
    FailureOr<FixedSequenceAlternatives> nested =
        compileFixedSequenceAlternatives(children.front(), resolvedClock);
    if (failed(nested) || nested->empty())
      return failure();
    for (FixedSequence &alternative : *nested) {
      if (alternative.ages.empty())
        return failure();
      alternative.firstMatchBoundaries.push_back(
          {{{first.getOperation(), 0}}, alternative.ages.size() - 1});
    }
    return nested;
  }

  if (auto simple = dyn_cast<semantic::SVSimpleAssertionExprOp>(operation)) {
    SmallVector<Operation *> children = getChildren(simple);
    // See the IEEE 1800-2017 16.7 note above: a known-false Boolean is a
    // regular never-matching sequence here too.
    if (children.size() != 1)
      return failure();
    if (!simple.getHasRepetition() &&
        isa<semantic::SVAssertionInstanceExpressionOp>(children.front()))
      return compileFixedSequenceAlternatives(children.front(), resolvedClock);

    // A finite consecutive range is the union of its exact repeat counts.
    // Count zero is retained as an empty trace so surrounding positive-delay
    // concatenation can apply the LRM empty-match rewrite exactly.
    if (simple.getHasRepetition() &&
        simple.getRepetitionKind() ==
            semantic::SVSequenceRepetitionKind::Consecutive &&
        !simple.getRepetitionIsUnbounded() && simple.getRepetitionMin() &&
        simple.getRepetitionMax() &&
        *simple.getRepetitionMax() >= *simple.getRepetitionMin()) {
      FixedSequenceAlternatives nested;
      if (isa<semantic::SVAssertionInstanceExpressionOp>(children.front())) {
        FailureOr<FixedSequenceAlternatives> compiled =
            compileFixedSequenceAlternatives(children.front(), resolvedClock);
        if (failed(compiled))
          return failure();
        nested = std::move(*compiled);
      } else {
        FixedSequence term;
        term.ages.resize(1);
        if (Operation *operand = getTwoStateLogicalNotOperand(children.front()))
          term.ages.front().negatedPredicates.push_back(operand);
        else
          term.ages.front().predicates.push_back(children.front());
        nested.push_back(std::move(term));
      }
      if (nested.empty() ||
          llvm::any_of(nested, [](const FixedSequence &alternative) {
            return alternative.emptyMatch || alternative.ages.empty() ||
                   !alternative.firstMatchBoundaries.empty();
          }))
        return failure();

      uint64_t minimum = *simple.getRepetitionMin();
      uint64_t maximum = *simple.getRepetitionMax();
      FixedSequenceAlternatives prefixes(1);
      FixedSequenceAlternatives results;
      if (minimum == 0) {
        FixedSequence empty;
        empty.emptyMatch = true;
        results.push_back(std::move(empty));
      }
      for (uint64_t count = 1; count <= maximum; ++count) {
        if (prefixes.size() > maxFixedSequenceAlternatives / nested.size())
          return failure();
        FixedSequenceAlternatives expanded;
        expanded.reserve(prefixes.size() * nested.size());
        for (const FixedSequence &prefix : prefixes) {
          for (const FixedSequence &suffix : nested) {
            FixedSequence combined = prefix;
            uint64_t offset = combined.ages.empty() ? 0 : 1;
            if (failed(appendFixedSequence(combined, suffix, offset)))
              return failure();
            expanded.push_back(std::move(combined));
          }
        }
        prefixes = std::move(expanded);
        if (count < minimum)
          continue;
        if (results.size() > maxFixedSequenceAlternatives - prefixes.size())
          return failure();
        llvm::append_range(results, prefixes);
      }
      return results;
    }
  }

  if (auto clocking =
          dyn_cast<semantic::SVClockingAssertionExprOp>(operation)) {
    SmallVector<Operation *> children = getChildren(clocking);
    if (children.size() != 2 || !resolvedClock ||
        !areEquivalentDirectClocks(resolvedClock, children.front()))
      return failure();
    return compileFixedSequenceAlternatives(children.back(), resolvedClock);
  }

  if (auto concat = dyn_cast<semantic::SVSequenceConcatExprOp>(operation)) {
    SmallVector<Operation *> children = getChildren(concat);
    ArrayAttr delays = concat.getDelays();
    if (children.empty() || delays.size() != children.size())
      return failure();
    FixedSequenceAlternatives results(1);
    for (auto [index, child] : llvm::enumerate(children)) {
      auto delay = dyn_cast<DictionaryAttr>(delays[index]);
      auto minimum = delay ? delay.getAs<IntegerAttr>("min") : IntegerAttr{};
      auto maximum = delay ? delay.getAs<IntegerAttr>("max") : IntegerAttr{};
      auto unbounded =
          delay ? delay.getAs<BoolAttr>("is_unbounded") : BoolAttr{};
      if (!minimum || !maximum || !unbounded || unbounded.getValue() ||
          minimum.getInt() < 0 || maximum.getInt() < minimum.getInt())
        return failure();
      FailureOr<FixedSequenceAlternatives> nested =
          compileFixedSequenceAlternatives(child, resolvedClock);
      if (failed(nested))
        return failure();
      uint64_t offsets =
          static_cast<uint64_t>(maximum.getInt() - minimum.getInt()) + 1;
      if (nested->empty() ||
          results.size() > maxFixedSequenceAlternatives / nested->size() ||
          results.size() * nested->size() >
              maxFixedSequenceAlternatives / offsets)
        return failure();
      FixedSequenceAlternatives expanded;
      expanded.reserve(results.size() * nested->size() * offsets);
      for (auto [prefixIndex, prefix] : llvm::enumerate(results))
        for (const FixedSequence &suffix : *nested)
          for (int64_t offset = minimum.getInt(); offset <= maximum.getInt();
               ++offset) {
            FixedSequence qualifiedSuffix = suffix;
            uint64_t activation =
                static_cast<uint64_t>(prefixIndex) * offsets +
                static_cast<uint64_t>(offset - minimum.getInt()) + 1;
            qualifyFirstMatchGroups(qualifiedSuffix, concat.getOperation(),
                                    activation);
            FixedSequence combined = prefix;
            if (isNeverMatchingEmptyFusion(combined, qualifiedSuffix,
                                           static_cast<uint64_t>(offset)))
              continue;
            if (failed(appendFixedSequence(combined, qualifiedSuffix,
                                           static_cast<uint64_t>(offset))))
              return failure();
            expanded.push_back(std::move(combined));
          }
      results = std::move(expanded);
    }
    return results;
  }

  if (auto caseProperty =
          dyn_cast<semantic::SVCaseAssertionExprOp>(operation)) {
    SmallVector<Operation *> children = getChildren(caseProperty);
    if (children.empty())
      return failure();
    Operation *selector = children.front();
    size_t childIndex = 1;
    SmallVector<Operation *> priorLabels;
    FixedSequenceAlternatives results;
    for (Attribute sizeAttr : caseProperty.getItemGroupSizes()) {
      auto size = dyn_cast<IntegerAttr>(sizeAttr);
      if (!size || size.getInt() <= 0)
        return failure();
      size_t labelCount = static_cast<size_t>(size.getInt());
      if (childIndex + labelCount >= children.size())
        return failure();
      ArrayRef<Operation *> labels(children.data() + childIndex, labelCount);
      childIndex += labelCount;
      FailureOr<FixedSequenceAlternatives> body =
          compileFixedSequenceAlternatives(children[childIndex++],
                                           resolvedClock);
      if (failed(body) || body->empty() ||
          body->size() >
              (maxFixedSequenceAlternatives - results.size()) / labelCount)
        return failure();
      for (Operation *label : labels) {
        for (const FixedSequence &bodyAlternative : *body) {
          if (bodyAlternative.ages.empty())
            return failure();
          FixedSequence alternative = bodyAlternative;
          for (Operation *prior : priorLabels)
            alternative.ages.front().caseGuards.push_back(
                {selector, prior, true});
          alternative.ages.front().caseGuards.push_back(
              {selector, label, false});
          results.push_back(std::move(alternative));
        }
      }
      llvm::append_range(priorLabels, labels);
    }

    FixedSequenceAlternatives fallback;
    if (caseProperty.getHasDefault()) {
      if (childIndex >= children.size())
        return failure();
      FailureOr<FixedSequenceAlternatives> compiledDefault =
          compileFixedSequenceAlternatives(children[childIndex++],
                                           resolvedClock);
      if (failed(compiledDefault) || compiledDefault->empty())
        return failure();
      fallback = std::move(*compiledDefault);
    } else {
      FixedSequence vacuous;
      vacuous.ages.resize(1);
      vacuous.vacuousSuccess = true;
      fallback.push_back(std::move(vacuous));
    }
    if (childIndex != children.size() ||
        results.size() > maxFixedSequenceAlternatives - fallback.size())
      return failure();
    for (FixedSequence &alternative : fallback) {
      if (alternative.ages.empty())
        return failure();
      for (Operation *prior : priorLabels)
        alternative.ages.front().caseGuards.push_back({selector, prior, true});
    }
    llvm::append_range(results, std::move(fallback));
    return results;
  }

  if (auto conditional =
          dyn_cast<semantic::SVConditionalAssertionExprOp>(operation)) {
    SmallVector<Operation *> children = getChildren(conditional);
    size_t expectedChildren = conditional.getHasElse() ? 3 : 2;
    if (children.size() != expectedChildren)
      return failure();

    Operation *condition = children.front();
    FailureOr<FixedSequenceAlternatives> thenAlternatives =
        compileFixedSequenceAlternatives(children[1], resolvedClock);
    if (failed(thenAlternatives) || thenAlternatives->empty())
      return failure();
    for (FixedSequence &alternative : *thenAlternatives) {
      if (alternative.ages.empty())
        return failure();
      alternative.ages.front().predicates.push_back(condition);
    }

    FixedSequenceAlternatives elseAlternatives;
    if (conditional.getHasElse()) {
      FailureOr<FixedSequenceAlternatives> compiledElse =
          compileFixedSequenceAlternatives(children[2], resolvedClock);
      if (failed(compiledElse) || compiledElse->empty())
        return failure();
      elseAlternatives = std::move(*compiledElse);
    } else {
      FixedSequence vacuous;
      vacuous.ages.resize(1);
      vacuous.vacuousSuccess = true;
      elseAlternatives.push_back(std::move(vacuous));
    }
    if (thenAlternatives->size() >
        maxFixedSequenceAlternatives - elseAlternatives.size())
      return failure();
    for (FixedSequence &alternative : elseAlternatives) {
      if (alternative.ages.empty())
        return failure();
      alternative.ages.front().negatedPredicates.push_back(condition);
    }
    llvm::append_range(*thenAlternatives, std::move(elseAlternatives));
    return std::move(*thenAlternatives);
  }

  if (auto unary = dyn_cast<semantic::SVUnaryAssertionExprOp>(operation)) {
    SmallVector<Operation *> children = getChildren(unary);
    if (children.size() != 1)
      return failure();

    if (unary.getOperatorKind() == semantic::SVAssertionUnaryOperator::Not) {
      FailureOr<FixedSequenceAlternatives> nested =
          compileFixedSequenceAlternatives(children.front(), resolvedClock);
      if (failed(nested) || nested->empty())
        return failure();
      if (!mayHaveVacuousResult(children.front()) &&
          llvm::none_of(*nested, [](const FixedSequence &alternative) {
            return alternative.vacuousSuccess;
          }))
        return complementOneCycleBooleanDNF(*nested);
      FailureOr<OneCyclePropertyDNF> property =
          compileOneCyclePropertyDNF(operation, resolvedClock);
      if (failed(property))
        return failure();
      return flattenOneCyclePropertySuccess(std::move(*property));
    }

    int64_t minimum = 0;
    int64_t maximum = 0;
    bool nextTime = unary.getOperatorKind() ==
                        semantic::SVAssertionUnaryOperator::NextTime ||
                    unary.getOperatorKind() ==
                        semantic::SVAssertionUnaryOperator::SNextTime;
    bool always =
        unary.getOperatorKind() == semantic::SVAssertionUnaryOperator::Always ||
        unary.getOperatorKind() == semantic::SVAssertionUnaryOperator::SAlways;
    bool eventually = unary.getOperatorKind() ==
                          semantic::SVAssertionUnaryOperator::Eventually ||
                      unary.getOperatorKind() ==
                          semantic::SVAssertionUnaryOperator::SEventually;
    bool intrinsicStrong = unary.getOperatorKind() ==
                               semantic::SVAssertionUnaryOperator::SNextTime ||
                           unary.getOperatorKind() ==
                               semantic::SVAssertionUnaryOperator::SAlways ||
                           unary.getOperatorKind() ==
                               semantic::SVAssertionUnaryOperator::SEventually;
    if (!nextTime && !always && !eventually)
      return failure();

    if (!unary.getHasRange()) {
      if (!nextTime)
        return failure();
      minimum = maximum = 1;
    } else {
      if (unary.getRangeIsUnbounded() || !unary.getRangeMin() ||
          !unary.getRangeMax())
        return failure();
      minimum = *unary.getRangeMin();
      maximum = *unary.getRangeMax();
    }
    if (minimum < 0 || maximum < minimum || maximum > 62 ||
        (nextTime && minimum != maximum))
      return failure();

    FailureOr<FixedSequenceAlternatives> nested =
        compileFixedSequenceAlternatives(children.front(), resolvedClock);
    if (failed(nested) || nested->empty())
      return failure();

    if (nextTime) {
      FixedSequenceAlternatives results;
      results.reserve(nested->size());
      for (const FixedSequence &alternative : *nested) {
        FixedSequence shifted;
        if (failed(appendFixedSequence(shifted, alternative,
                                       static_cast<uint64_t>(minimum))))
          return failure();
        shifted.intrinsicEndStrong = intrinsicStrong;
        shifted.hasIntrinsicEndStrength = true;
        results.push_back(std::move(shifted));
      }
      return results;
    }

    uint64_t offsets = static_cast<uint64_t>(maximum - minimum) + 1;
    if (eventually) {
      if (nested->size() > maxFixedSequenceAlternatives / offsets)
        return failure();
      FixedSequenceAlternatives results;
      results.reserve(nested->size() * offsets);
      for (int64_t delay = minimum; delay <= maximum; ++delay) {
        for (const FixedSequence &alternative : *nested) {
          FixedSequence qualifiedAlternative = alternative;
          qualifyFirstMatchGroups(qualifiedAlternative, unary.getOperation(),
                                  static_cast<uint64_t>(delay - minimum) + 1);
          FixedSequence shifted;
          if (failed(appendFixedSequence(shifted, qualifiedAlternative,
                                         static_cast<uint64_t>(delay))))
            return failure();
          shifted.intrinsicEndStrong = intrinsicStrong;
          shifted.hasIntrinsicEndStrength = true;
          results.push_back(std::move(shifted));
        }
      }
      return results;
    }

    FixedSequenceAlternatives results(1);
    for (int64_t delay = minimum; delay <= maximum; ++delay) {
      if (results.size() > maxFixedSequenceAlternatives / nested->size())
        return failure();
      FixedSequenceAlternatives expanded;
      expanded.reserve(results.size() * nested->size());
      for (const FixedSequence &prefix : results) {
        for (const FixedSequence &alternative : *nested) {
          FixedSequence qualifiedAlternative = alternative;
          qualifyFirstMatchGroups(qualifiedAlternative, unary.getOperation(),
                                  static_cast<uint64_t>(delay - minimum) + 1);
          FixedSequence combined = prefix;
          if (failed(mergeFixedSequenceAt(combined, qualifiedAlternative,
                                          static_cast<uint64_t>(delay))))
            return failure();
          expanded.push_back(std::move(combined));
        }
      }
      results = std::move(expanded);
    }
    for (FixedSequence &result : results) {
      result.intrinsicEndStrong = intrinsicStrong;
      result.hasIntrinsicEndStrength = true;
    }
    return results;
  }

  auto binary = dyn_cast<semantic::SVBinaryAssertionExprOp>(operation);
  SmallVector<Operation *> operands =
      binary ? getChildren(binary) : SmallVector<Operation *>{};
  if (!binary || operands.size() != 2)
    return failure();
  FailureOr<FixedSequenceAlternatives> lhs =
      compileFixedSequenceAlternatives(operands.front(), resolvedClock);
  FailureOr<FixedSequenceAlternatives> rhs =
      compileFixedSequenceAlternatives(operands.back(), resolvedClock);
  // A side that never matches (16.9.2.1) contributes no alternative to an or.
  if (succeeded(lhs) && succeeded(rhs) && (lhs->empty() || rhs->empty()) &&
      binary.getOperatorKind() == semantic::SVAssertionBinaryOperator::Or)
    return lhs->empty() ? std::move(*rhs) : std::move(*lhs);
  if (failed(lhs) || failed(rhs) || lhs->empty() || rhs->empty())
    return failure();

  auto hasMatchItems = [](const FixedSequence &sequence) {
    return llvm::any_of(sequence.ages, [](const FixedSequenceAge &age) {
      return !age.matchItems.empty();
    });
  };
  // Each alternative of sequence or keeps its own assignments. The
  // implication monitor preserves that branch-local flow (LRM 28466–28472).
  if (binary.getOperatorKind() != semantic::SVAssertionBinaryOperator::Or &&
      (llvm::any_of(*lhs, hasMatchItems) || llvm::any_of(*rhs, hasMatchItems)))
    return failure();
  auto hasVacuousAlternative = [](const FixedSequence &sequence) {
    return sequence.vacuousSuccess;
  };
  bool hasVacuousOperand = llvm::any_of(*lhs, hasVacuousAlternative) ||
                           llvm::any_of(*rhs, hasVacuousAlternative);
  bool lhsMayBeVacuous = mayHaveVacuousResult(operands.front());
  bool rhsMayBeVacuous = mayHaveVacuousResult(operands.back());
  bool hiddenVacuityNeedsExact = false;
  switch (binary.getOperatorKind()) {
  case semantic::SVAssertionBinaryOperator::Implies:
    hiddenVacuityNeedsExact = lhsMayBeVacuous || rhsMayBeVacuous;
    break;
  case semantic::SVAssertionBinaryOperator::And:
  case semantic::SVAssertionBinaryOperator::Or:
  case semantic::SVAssertionBinaryOperator::Iff:
    hiddenVacuityNeedsExact = lhsMayBeVacuous && rhsMayBeVacuous;
    break;
  default:
    break;
  }
  if (hasVacuousOperand || hiddenVacuityNeedsExact) {
    switch (binary.getOperatorKind()) {
    case semantic::SVAssertionBinaryOperator::And:
    case semantic::SVAssertionBinaryOperator::Or:
    case semantic::SVAssertionBinaryOperator::Iff:
    case semantic::SVAssertionBinaryOperator::Implies: {
      FailureOr<OneCyclePropertyDNF> property =
          compileOneCyclePropertyDNF(operation, resolvedClock);
      if (failed(property))
        return failure();
      return flattenOneCyclePropertySuccess(std::move(*property));
    }
    default:
      return failure();
    }
  }

  switch (binary.getOperatorKind()) {
  case semantic::SVAssertionBinaryOperator::Or: {
    if (lhs->size() > maxFixedSequenceAlternatives - rhs->size())
      return failure();
    llvm::append_range(*lhs, std::move(*rhs));
    return std::move(*lhs);
  }
  case semantic::SVAssertionBinaryOperator::And:
  case semantic::SVAssertionBinaryOperator::Intersect: {
    if (lhs->size() > maxFixedSequenceAlternatives / rhs->size())
      return failure();
    FixedSequenceAlternatives results;
    results.reserve(lhs->size() * rhs->size());
    bool intersect = binary.getOperatorKind() ==
                     semantic::SVAssertionBinaryOperator::Intersect;
    for (const FixedSequence &left : *lhs) {
      for (const FixedSequence &right : *rhs) {
        if (intersect && left.ages.size() != right.ages.size())
          continue;
        FixedSequence combined;
        combined.ages.resize(std::max(left.ages.size(), right.ages.size()));
        combined.vacuousSuccess = left.vacuousSuccess || right.vacuousSuccess;
        combined.intrinsicEndStrong = conjoinIntrinsicEndStrength(
            left.intrinsicEndStrong, right.intrinsicEndStrong);
        combined.hasIntrinsicEndStrength =
            left.hasIntrinsicEndStrength || right.hasIntrinsicEndStrength;
        for (auto [age, value] : llvm::enumerate(left.ages)) {
          llvm::append_range(combined.ages[age].predicates, value.predicates);
          llvm::append_range(combined.ages[age].negatedPredicates,
                             value.negatedPredicates);
          llvm::append_range(combined.ages[age].caseGuards, value.caseGuards);
        }
        for (auto [age, value] : llvm::enumerate(right.ages)) {
          llvm::append_range(combined.ages[age].predicates, value.predicates);
          llvm::append_range(combined.ages[age].negatedPredicates,
                             value.negatedPredicates);
          llvm::append_range(combined.ages[age].caseGuards, value.caseGuards);
        }
        llvm::append_range(combined.firstMatchBoundaries,
                           left.firstMatchBoundaries);
        llvm::append_range(combined.firstMatchBoundaries,
                           right.firstMatchBoundaries);
        results.push_back(std::move(combined));
      }
    }
    if (results.empty())
      return failure();
    return results;
  }
  case semantic::SVAssertionBinaryOperator::Throughout: {
    if (lhs->size() != 1 || lhs->front().ages.size() != 1)
      return failure();
    if (!lhs->front().firstMatchBoundaries.empty() ||
        lhs->front().vacuousSuccess)
      return failure();
    const FixedSequenceAge &guard = lhs->front().ages.front();
    for (FixedSequence &sequence : *rhs) {
      for (FixedSequenceAge &age : sequence.ages) {
        llvm::append_range(age.predicates, guard.predicates);
        llvm::append_range(age.negatedPredicates, guard.negatedPredicates);
        llvm::append_range(age.caseGuards, guard.caseGuards);
      }
    }
    return std::move(*rhs);
  }
  case semantic::SVAssertionBinaryOperator::Within: {
    FixedSequenceAlternatives results;
    for (const FixedSequence &inner : *lhs) {
      for (auto [outerIndex, outer] : llvm::enumerate(*rhs)) {
        if (inner.ages.size() > outer.ages.size())
          continue;
        size_t placements = outer.ages.size() - inner.ages.size() + 1;
        if (placements > maxFixedSequenceAlternatives ||
            results.size() > maxFixedSequenceAlternatives - placements)
          return failure();
        for (size_t offset = 0; offset < placements; ++offset) {
          FixedSequence combined = outer;
          combined.vacuousSuccess |= inner.vacuousSuccess;
          combined.intrinsicEndStrong = conjoinIntrinsicEndStrength(
              outer.intrinsicEndStrong, inner.intrinsicEndStrong);
          combined.hasIntrinsicEndStrength =
              outer.hasIntrinsicEndStrength || inner.hasIntrinsicEndStrength;
          for (auto [age, value] : llvm::enumerate(inner.ages)) {
            llvm::append_range(combined.ages[offset + age].predicates,
                               value.predicates);
            llvm::append_range(combined.ages[offset + age].negatedPredicates,
                               value.negatedPredicates);
            llvm::append_range(combined.ages[offset + age].caseGuards,
                               value.caseGuards);
          }
          for (FirstMatchBoundary boundary : inner.firstMatchBoundaries) {
            boundary.groupPath.push_back(
                {binary.getOperation(),
                 static_cast<uint64_t>(outerIndex) * 64 + offset + 1});
            boundary.age += offset;
            combined.firstMatchBoundaries.push_back(boundary);
          }
          results.push_back(std::move(combined));
        }
      }
    }
    if (results.empty())
      return failure();
    return results;
  }
  case semantic::SVAssertionBinaryOperator::Iff: {
    FailureOr<FixedSequenceAlternatives> negatedLhs =
        complementOneCycleBooleanDNF(*lhs);
    FailureOr<FixedSequenceAlternatives> negatedRhs =
        complementOneCycleBooleanDNF(*rhs);
    FailureOr<FixedSequenceAlternatives> bothTrue =
        conjoinOneCycleBooleanDNFs(*lhs, *rhs);
    if (failed(negatedLhs) || failed(negatedRhs) || failed(bothTrue))
      return failure();
    FailureOr<FixedSequenceAlternatives> bothFalse =
        conjoinOneCycleBooleanDNFs(*negatedLhs, *negatedRhs);
    if (failed(bothFalse) ||
        bothTrue->size() > maxFixedSequenceAlternatives - bothFalse->size())
      return failure();
    llvm::append_range(*bothTrue, std::move(*bothFalse));
    return std::move(*bothTrue);
  }
  case semantic::SVAssertionBinaryOperator::Implies: {
    FailureOr<FixedSequenceAlternatives> antecedentFalse =
        complementOneCycleBooleanDNF(*lhs);
    FailureOr<FixedSequenceAlternatives> consequentTrue =
        conjoinOneCycleBooleanDNFs(*lhs, *rhs);
    if (failed(antecedentFalse) || failed(consequentTrue) ||
        antecedentFalse->size() >
            maxFixedSequenceAlternatives - consequentTrue->size())
      return failure();
    for (FixedSequence &alternative : *antecedentFalse)
      alternative.vacuousSuccess = true;
    llvm::append_range(*antecedentFalse, std::move(*consequentTrue));
    return std::move(*antecedentFalse);
  }
  default:
    return failure();
  }
}

static FailureOr<OneCyclePropertyDNF>
compileOneCyclePropertyDNF(Operation *operation, Operation *resolvedClock) {
  auto appendAlternatives = [&](OneCyclePropertyDNF &property, bool truth,
                                bool vacuous,
                                FixedSequenceAlternatives alternatives) {
    FixedSequenceAlternatives &destination =
        property.alternatives[truth][vacuous];
    if (destination.size() > maxFixedSequenceAlternatives - alternatives.size())
      return failure();
    llvm::append_range(destination, std::move(alternatives));
    return success();
  };
  auto gatePredicate = [](OneCyclePropertyDNF &property, Operation *predicate,
                          bool negated) {
    for (bool truth : {false, true}) {
      for (bool vacuous : {false, true}) {
        for (FixedSequence &alternative :
             property.alternatives[truth][vacuous]) {
          if (alternative.ages.size() != 1)
            return failure();
          if (negated)
            alternative.ages.front().negatedPredicates.push_back(predicate);
          else
            alternative.ages.front().predicates.push_back(predicate);
        }
      }
    }
    return success();
  };
  auto gateCase = [](OneCyclePropertyDNF &property, Operation *selector,
                     ArrayRef<Operation *> priorLabels, Operation *label) {
    for (bool truth : {false, true}) {
      for (bool vacuous : {false, true}) {
        for (FixedSequence &alternative :
             property.alternatives[truth][vacuous]) {
          if (alternative.ages.size() != 1)
            return failure();
          for (Operation *prior : priorLabels)
            alternative.ages.front().caseGuards.push_back(
                {selector, prior, true});
          if (label)
            alternative.ages.front().caseGuards.push_back(
                {selector, label, false});
        }
      }
    }
    return success();
  };

  if (auto instance =
          dyn_cast<semantic::SVAssertionInstanceExpressionOp>(operation)) {
    FailureOr<Operation *> body = getExpandedAssertionBody(instance);
    if (failed(body))
      return failure();
    return compileOneCyclePropertyDNF(*body, resolvedClock);
  }

  if (auto simple = dyn_cast<semantic::SVSimpleAssertionExprOp>(operation)) {
    SmallVector<Operation *> children = getChildren(simple);
    if (!simple.getIsNull() && !simple.getHasRepetition() &&
        children.size() == 1 &&
        isa<semantic::SVAssertionInstanceExpressionOp>(children.front()))
      return compileOneCyclePropertyDNF(children.front(), resolvedClock);
  }

  if (auto conditional =
          dyn_cast<semantic::SVConditionalAssertionExprOp>(operation)) {
    SmallVector<Operation *> children = getChildren(conditional);
    size_t expectedChildren = conditional.getHasElse() ? 3 : 2;
    if (children.size() != expectedChildren)
      return failure();

    FailureOr<OneCyclePropertyDNF> thenProperty =
        compileOneCyclePropertyDNF(children[1], resolvedClock);
    if (failed(thenProperty) ||
        failed(gatePredicate(*thenProperty, children.front(), false)))
      return failure();
    OneCyclePropertyDNF result = std::move(*thenProperty);

    OneCyclePropertyDNF elseProperty;
    if (conditional.getHasElse()) {
      FailureOr<OneCyclePropertyDNF> compiled =
          compileOneCyclePropertyDNF(children[2], resolvedClock);
      if (failed(compiled))
        return failure();
      elseProperty = std::move(*compiled);
    } else {
      FixedSequence vacuous;
      vacuous.ages.resize(1);
      elseProperty.alternatives[true][true].push_back(std::move(vacuous));
    }
    if (failed(gatePredicate(elseProperty, children.front(), true)))
      return failure();
    for (bool truth : {false, true})
      for (bool vacuous : {false, true})
        if (failed(appendAlternatives(
                result, truth, vacuous,
                std::move(elseProperty.alternatives[truth][vacuous]))))
          return failure();
    return result;
  }

  if (auto caseProperty =
          dyn_cast<semantic::SVCaseAssertionExprOp>(operation)) {
    SmallVector<Operation *> children = getChildren(caseProperty);
    if (children.empty())
      return failure();
    Operation *selector = children.front();
    size_t childIndex = 1;
    SmallVector<Operation *> priorLabels;
    OneCyclePropertyDNF result;
    for (Attribute sizeAttr : caseProperty.getItemGroupSizes()) {
      auto size = dyn_cast<IntegerAttr>(sizeAttr);
      if (!size || size.getInt() <= 0)
        return failure();
      size_t labelCount = static_cast<size_t>(size.getInt());
      if (childIndex + labelCount >= children.size())
        return failure();
      ArrayRef<Operation *> labels(children.data() + childIndex, labelCount);
      childIndex += labelCount;
      FailureOr<OneCyclePropertyDNF> body =
          compileOneCyclePropertyDNF(children[childIndex++], resolvedClock);
      if (failed(body))
        return failure();
      for (Operation *label : labels) {
        OneCyclePropertyDNF selected = *body;
        if (failed(gateCase(selected, selector, priorLabels, label)))
          return failure();
        for (bool truth : {false, true})
          for (bool vacuous : {false, true})
            if (failed(appendAlternatives(
                    result, truth, vacuous,
                    std::move(selected.alternatives[truth][vacuous]))))
              return failure();
      }
      llvm::append_range(priorLabels, labels);
    }

    OneCyclePropertyDNF fallback;
    if (caseProperty.getHasDefault()) {
      if (childIndex >= children.size())
        return failure();
      FailureOr<OneCyclePropertyDNF> compiled =
          compileOneCyclePropertyDNF(children[childIndex++], resolvedClock);
      if (failed(compiled))
        return failure();
      fallback = std::move(*compiled);
    } else {
      FixedSequence vacuous;
      vacuous.ages.resize(1);
      fallback.alternatives[true][true].push_back(std::move(vacuous));
    }
    if (childIndex != children.size() ||
        failed(gateCase(fallback, selector, priorLabels, nullptr)))
      return failure();
    for (bool truth : {false, true})
      for (bool vacuous : {false, true})
        if (failed(appendAlternatives(
                result, truth, vacuous,
                std::move(fallback.alternatives[truth][vacuous]))))
          return failure();
    return result;
  }

  if (auto unary = dyn_cast<semantic::SVUnaryAssertionExprOp>(operation)) {
    SmallVector<Operation *> children = getChildren(unary);
    if (unary.getOperatorKind() == semantic::SVAssertionUnaryOperator::Not) {
      if (unary.getHasRange() || children.size() != 1)
        return failure();
      FailureOr<OneCyclePropertyDNF> operand =
          compileOneCyclePropertyDNF(children.front(), resolvedClock);
      if (failed(operand))
        return failure();
      OneCyclePropertyDNF result;
      for (bool truth : {false, true})
        for (bool vacuous : {false, true})
          result.alternatives[!truth][vacuous] =
              std::move(operand->alternatives[truth][vacuous]);
      return result;
    }
  }

  if (auto binary = dyn_cast<semantic::SVBinaryAssertionExprOp>(operation)) {
    semantic::SVAssertionBinaryOperator kind = binary.getOperatorKind();
    bool supported = kind == semantic::SVAssertionBinaryOperator::And ||
                     kind == semantic::SVAssertionBinaryOperator::Or ||
                     kind == semantic::SVAssertionBinaryOperator::Iff ||
                     kind == semantic::SVAssertionBinaryOperator::Implies;
    if (supported) {
      SmallVector<Operation *> operands = getChildren(binary);
      if (operands.size() != 2)
        return failure();
      FailureOr<OneCyclePropertyDNF> lhs =
          compileOneCyclePropertyDNF(operands.front(), resolvedClock);
      FailureOr<OneCyclePropertyDNF> rhs =
          compileOneCyclePropertyDNF(operands.back(), resolvedClock);
      if (failed(lhs) || failed(rhs))
        return failure();

      OneCyclePropertyDNF result;
      for (bool leftTruth : {false, true}) {
        for (bool leftVacuous : {false, true}) {
          ArrayRef<FixedSequence> left =
              lhs->alternatives[leftTruth][leftVacuous];
          if (left.empty())
            continue;
          for (bool rightTruth : {false, true}) {
            for (bool rightVacuous : {false, true}) {
              ArrayRef<FixedSequence> right =
                  rhs->alternatives[rightTruth][rightVacuous];
              if (right.empty())
                continue;
              bool truth = false;
              bool vacuous = false;
              switch (kind) {
              case semantic::SVAssertionBinaryOperator::And:
                truth = leftTruth && rightTruth;
                vacuous = leftVacuous && rightVacuous;
                break;
              case semantic::SVAssertionBinaryOperator::Or:
                truth = leftTruth || rightTruth;
                vacuous = leftVacuous && rightVacuous;
                break;
              case semantic::SVAssertionBinaryOperator::Iff:
                truth = leftTruth == rightTruth;
                vacuous = leftVacuous && rightVacuous;
                break;
              case semantic::SVAssertionBinaryOperator::Implies:
                truth = !leftTruth || rightTruth;
                vacuous = !leftTruth || leftVacuous || rightVacuous;
                break;
              default:
                llvm_unreachable("filtered one-cycle property operator");
              }
              FailureOr<FixedSequenceAlternatives> product =
                  conjoinOneCycleBooleanDNFs(left, right);
              if (failed(product) ||
                  failed(appendAlternatives(result, truth, vacuous,
                                            std::move(*product))))
                return failure();
            }
          }
        }
      }
      return result;
    }
  }

  FailureOr<FixedSequenceAlternatives> successful =
      compileFixedSequenceAlternatives(operation, resolvedClock);
  if (failed(successful) || successful->empty() ||
      llvm::any_of(*successful, [](const FixedSequence &alternative) {
        return !isOneCycleBooleanCube(alternative);
      }))
    return failure();
  FailureOr<FixedSequenceAlternatives> failedProperty =
      complementOneCycleBooleanDNF(*successful);
  if (failed(failedProperty))
    return failure();
  OneCyclePropertyDNF result;
  result.alternatives[true][false] = std::move(*successful);
  result.alternatives[false][false] = std::move(*failedProperty);
  return result;
}

static Operation *unwrapAssertionInstance(Operation *operation) {
  while (true) {
    if (auto instance =
            dyn_cast<semantic::SVAssertionInstanceExpressionOp>(operation)) {
      FailureOr<Operation *> body = getExpandedAssertionBody(instance);
      if (failed(body))
        return nullptr;
      operation = *body;
      continue;
    }
    auto simple = dyn_cast<semantic::SVSimpleAssertionExprOp>(operation);
    SmallVector<Operation *> children =
        simple ? getChildren(simple) : SmallVector<Operation *>{};
    if (simple && !simple.getIsNull() && !simple.getHasRepetition() &&
        children.size() == 1 &&
        isa<semantic::SVAssertionInstanceExpressionOp>(children.front())) {
      operation = children.front();
      continue;
    }
    return operation;
  }
}

/// Return the uniform intrinsic end strength of a directly bounded temporal
/// property, or std::nullopt when its completion depends on progress phase.
/// A direct temporal unary over an EOS-insensitive one-cycle property is
/// uniform. An and/or tree is uniform only when every leaf has the same rule.
static std::optional<bool>
analyzeUniformIntrinsicEndStrength(Operation *candidate,
                                   Operation *resolvedClock) {
  candidate = unwrapAssertionInstance(candidate);
  if (!candidate)
    return std::nullopt;
  if (auto unary = dyn_cast<semantic::SVUnaryAssertionExprOp>(candidate)) {
    bool strong = unary.getOperatorKind() ==
                      semantic::SVAssertionUnaryOperator::SNextTime ||
                  unary.getOperatorKind() ==
                      semantic::SVAssertionUnaryOperator::SAlways ||
                  unary.getOperatorKind() ==
                      semantic::SVAssertionUnaryOperator::SEventually;
    bool temporal =
        strong ||
        unary.getOperatorKind() ==
            semantic::SVAssertionUnaryOperator::NextTime ||
        unary.getOperatorKind() == semantic::SVAssertionUnaryOperator::Always ||
        unary.getOperatorKind() ==
            semantic::SVAssertionUnaryOperator::Eventually;
    SmallVector<Operation *> children = getChildren(unary);
    if (!temporal || children.size() != 1)
      return std::nullopt;
    FailureOr<FixedSequenceAlternatives> nested =
        compileFixedSequenceAlternatives(children.front(), resolvedClock);
    if (failed(nested) || nested->empty() ||
        llvm::any_of(*nested, [](const FixedSequence &alternative) {
          return alternative.ages.size() != 1 || alternative.emptyMatch ||
                 alternative.vacuousSuccess ||
                 !alternative.firstMatchBoundaries.empty() ||
                 !alternative.ages.front().matchItems.empty() ||
                 alternative.intrinsicEndStrong.has_value() ||
                 alternative.hasIntrinsicEndStrength;
        }))
      return std::nullopt;
    return strong;
  }
  auto binary = dyn_cast<semantic::SVBinaryAssertionExprOp>(candidate);
  if (!binary ||
      (binary.getOperatorKind() != semantic::SVAssertionBinaryOperator::And &&
       binary.getOperatorKind() != semantic::SVAssertionBinaryOperator::Or))
    return std::nullopt;
  SmallVector<Operation *> children = getChildren(binary);
  if (children.size() != 2)
    return std::nullopt;
  std::optional<bool> lhs =
      analyzeUniformIntrinsicEndStrength(children.front(), resolvedClock);
  std::optional<bool> rhs =
      analyzeUniformIntrinsicEndStrength(children.back(), resolvedClock);
  if (!lhs || lhs != rhs)
    return std::nullopt;
  return lhs;
}

} // namespace

LogicalResult
UnitLowering::lowerSequenceEndpointMonitor(ArrayRef<Operation *> roots) {
  if (roots.empty() || roots.size() > 2)
    return function.emitError(
               "sequence endpoint monitor requires one assertion instance "
               "and an optional resolved default clock"),
           failure();
  auto instance =
      dyn_cast<semantic::SVAssertionInstanceExpressionOp>(roots.front());
  if (!instance)
    return emitError(getSemanticLocation(roots.front()))
               << "sequence endpoint monitor has no assertion instance",
           failure();
  if (instance.getLocalVariableCount() != 0)
    return emitError(getSemanticLocation(instance))
               << "sequence endpoint monitor does not support local "
                  "variables",
           failure();
  FailureOr<Operation *> expanded = getExpandedAssertionBody(instance);
  if (failed(expanded))
    return emitError(getSemanticLocation(instance))
               << "sequence endpoint monitor requires a nonrecursive "
                  "expanded instance without local variables",
           failure();
  Operation *resolvedClock = nullptr;
  if (roots.size() == 2 &&
      sim::has<sim::metadata::SequenceEndpointDefaultClock>(roots.back()))
    resolvedClock = roots.back();
  auto clocking = dyn_cast<semantic::SVClockingAssertionExprOp>(*expanded);
  SmallVector<Operation *> clocked =
      clocking ? getChildren(clocking) : SmallVector<Operation *>{};
  Operation *sequence = *expanded;
  if (clocking && clocked.size() == 2) {
    resolvedClock = clocked.front();
    sequence = clocked.back();
  } else if (clocking || !resolvedClock) {
    return emitError(getSemanticLocation(*expanded))
               << "sequence endpoint monitor requires a resolved clock",
           failure();
  }
  auto clock = dyn_cast<semantic::SVSignalEventControlOp>(resolvedClock);
  if (!clock || getChildren(clock).size() != (clock.getHasIff() ? 2u : 1u) ||
      !isAddressableExpression(getChildren(clock).front()))
    return emitError(getSemanticLocation(resolvedClock))
               << "sequence endpoint monitor requires one direct signal "
                  "edge clock",
           failure();
  FailureOr<FixedSequenceAlternatives> compiled =
      compileFixedSequenceAlternatives(sequence, resolvedClock);
  if (failed(compiled) || compiled->empty() ||
      llvm::any_of(*compiled, [](const FixedSequence &alternative) {
        return alternative.ages.empty() || alternative.ages.size() > 63 ||
               alternative.emptyMatch || alternative.vacuousSuccess ||
               alternative.hasIntrinsicEndStrength ||
               !alternative.firstMatchBoundaries.empty() ||
               llvm::any_of(alternative.ages, [](const FixedSequenceAge &age) {
                 return !age.matchItems.empty() || !age.caseGuards.empty();
               });
      }))
    return emitError(getSemanticLocation(sequence))
               << "sequence endpoint monitor supports Boolean terms, "
                  "bounded ## delay ranges, and bounded consecutive "
                  "repetition with at most 63 cycles per trace",
           failure();

  auto endpointPath = sim::get<sim::metadata::SequenceEndpointPath>(function);
  Value endpoint =
      endpointPath ? values.lookup(endpointPath.getValue()) : Value{};
  if (!endpoint || !isa<sim::EventType>(endpoint.getType()))
    return function.emitError(
               "sequence endpoint monitor has no endpoint event capture"),
           failure();
  sim::remove<sim::metadata::SequenceEndpointMonitor>(function);
  sim::remove<sim::metadata::SequenceEndpointPath>(function);

  Location location = getSemanticLocation(instance);
  function->setAttr(
      "home_region",
      sim::EventRegionAttr::get(function.getContext(), monitorHomeRegion));
  Type stateType = builder.getI64Type();
  Value zero = arith::ConstantOp::create(builder, location, stateType,
                                         builder.getI64IntegerAttr(0));
  SmallVector<Value> stateStorages;
  stateStorages.reserve(compiled->size());
  for (const FixedSequence &alternative : *compiled)
    stateStorages.push_back(
        alternative.ages.size() > 1
            ? sim::SimRefAllocOp::create(
                  builder, location,
                  sim::RefType::get(function.getContext(), stateType), zero)
            : Value{});

  Block *wait = addBlock();
  Block *sample = addBlock();
  emitBranch(wait);
  setCurrent(wait);
  llvm::SmallPtrSet<Block *, 8> existing;
  for (Block &block : function.getBody())
    existing.insert(&block);
  if (failed(emitEventSuspend(clock, sample)))
    return failure();
  // An `iff` condition can add blocks of its own to the wait.
  for (Block &block : function.getBody())
    if ((&block == wait || !existing.contains(&block)) && !block.empty() &&
        sim::isSuspensionOp(&block.back()))
      block.back().setAttr("resume_region",
                           sim::EventRegionAttr::get(function.getContext(),
                                                     monitorResumeRegion));
  setCurrent(sample);

  bool savedSampleAssertionValues = sampleAssertionValues;
  sampleAssertionValues = true;
  Operation *savedSampledClock = activeSampledClock;
  activeSampledClock = clock;
  llvm::scope_exit restoreSampling([&] {
    sampleAssertionValues = savedSampleAssertionValues;
    activeSampledClock = savedSampledClock;
  });

  llvm::DenseMap<Operation *, Value> predicateCache;
  auto evaluateAge = [&](const FixedSequenceAge &age) -> FailureOr<Value> {
    Value result = arith::ConstantOp::create(
        builder, location, builder.getI1Type(), builder.getBoolAttr(true));
    auto evaluatePredicate = [&](Operation *predicate) -> FailureOr<Value> {
      Value truth;
      if (auto found = predicateCache.find(predicate);
          found != predicateCache.end()) {
        truth = found->second;
      } else {
        FailureOr<Value> value = lowerExpression(predicate);
        if (failed(value))
          return failure();
        FailureOr<Value> converted =
            truthValue(*value, getSemanticLocation(predicate));
        if (failed(converted))
          return failure();
        truth = *converted;
        predicateCache[predicate] = truth;
      }
      return truth;
    };
    for (Operation *predicate : age.predicates) {
      FailureOr<Value> truth = evaluatePredicate(predicate);
      if (failed(truth))
        return failure();
      result = arith::AndIOp::create(builder, location, result, *truth);
    }
    for (Operation *predicate : age.negatedPredicates) {
      FailureOr<Value> truth = evaluatePredicate(predicate);
      if (failed(truth))
        return failure();
      Value negated = arith::XOrIOp::create(
          builder, location, *truth,
          arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                    builder.getBoolAttr(true)));
      result = arith::AndIOp::create(builder, location, result, negated);
    }
    return result;
  };
  auto triggerIf = [&](Value condition) {
    Block *trigger = addBlock();
    Block *continuation = addBlock();
    cf::CondBranchOp::create(builder, location, condition, trigger,
                             ValueRange{}, continuation, ValueRange{});
    setCurrent(trigger);
    sim::SimEventTriggerOp::create(builder, location, endpoint, Value{},
                                   builder.getBoolAttr(false),
                                   schedule::EventSiteAttr{}, UnitAttr{});
    emitBranch(continuation);
    setCurrent(continuation);
  };

  Value endpointMatch = arith::ConstantOp::create(
      builder, location, builder.getI1Type(), builder.getBoolAttr(false));
  for (auto [alternative, stateStorage] :
       llvm::zip_equal(*compiled, stateStorages)) {
    Value state = stateStorage ? sim::SimRefLoadOp::create(
                                     builder, location, stateType, stateStorage)
                               : zero;
    Value nextState = zero;
    for (uint64_t age = 1; age < alternative.ages.size(); ++age) {
      Value mask = arith::ConstantOp::create(
          builder, location, stateType,
          builder.getI64IntegerAttr(uint64_t{1} << age));
      Value presentBits = arith::AndIOp::create(builder, location, state, mask);
      Value active = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ne, presentBits, zero);
      FailureOr<Value> matches = evaluateAge(alternative.ages[age]);
      if (failed(matches))
        return failure();
      Value advances =
          arith::AndIOp::create(builder, location, active, *matches);
      if (age + 1 == alternative.ages.size()) {
        endpointMatch =
            arith::OrIOp::create(builder, location, endpointMatch, advances);
      } else {
        Value nextMask = arith::ConstantOp::create(
            builder, location, stateType,
            builder.getI64IntegerAttr(uint64_t{1} << (age + 1)));
        Value advancedBit = arith::SelectOp::create(builder, location, advances,
                                                    nextMask, zero);
        nextState =
            arith::OrIOp::create(builder, location, nextState, advancedBit);
      }
    }

    FailureOr<Value> starts = evaluateAge(alternative.ages.front());
    if (failed(starts))
      return failure();
    if (alternative.ages.size() == 1) {
      endpointMatch =
          arith::OrIOp::create(builder, location, endpointMatch, *starts);
    } else {
      Value nextMask = arith::ConstantOp::create(builder, location, stateType,
                                                 builder.getI64IntegerAttr(2));
      Value startedBit =
          arith::SelectOp::create(builder, location, *starts, nextMask, zero);
      nextState =
          arith::OrIOp::create(builder, location, nextState, startedBit);
    }
    if (stateStorage)
      sim::SimRefStoreOp::create(builder, location, nextState, stateStorage);
  }
  triggerIf(endpointMatch);
  cf::BranchOp::create(builder, location, wait);
  return success();
}

struct GlobalFuturePropertyPlan {
  FixedSequenceAlternatives property;
  FixedSequenceAlternatives antecedent;
  FixedSequenceAlternatives consequent;
  bool implication = false;
  bool nonoverlapped = false;
};

static constexpr StringLiteral globalFutureVacuousCapture =
    ".$global_future_vacuous";

static bool isGlobalFutureOneCycleAlternative(const FixedSequence &sequence) {
  return sequence.ages.size() == 1 && !sequence.emptyMatch &&
         !sequence.vacuousSuccess && !sequence.hasIntrinsicEndStrength &&
         sequence.firstMatchBoundaries.empty() &&
         sequence.ages.front().matchItems.empty();
}

static FailureOr<GlobalFuturePropertyPlan>
compileGlobalFutureProperty(Operation *property, Operation *clock) {
  GlobalFuturePropertyPlan result;
  if (auto binary = dyn_cast<semantic::SVBinaryAssertionExprOp>(property);
      binary &&
      (binary.getOperatorKind() ==
           semantic::SVAssertionBinaryOperator::OverlappedImplication ||
       binary.getOperatorKind() ==
           semantic::SVAssertionBinaryOperator::NonOverlappedImplication)) {
    SmallVector<Operation *> operands = getChildren(binary);
    if (operands.size() != 2)
      return failure();
    FailureOr<FixedSequenceAlternatives> lhs =
        compileFixedSequenceAlternatives(operands.front(), clock);
    FailureOr<FixedSequenceAlternatives> rhs =
        compileFixedSequenceAlternatives(operands.back(), clock);
    if (failed(lhs) || failed(rhs) || lhs->empty() || rhs->empty() ||
        !llvm::all_of(*lhs, isGlobalFutureOneCycleAlternative) ||
        !llvm::all_of(*rhs, isGlobalFutureOneCycleAlternative))
      return failure();
    result.antecedent = std::move(*lhs);
    result.consequent = std::move(*rhs);
    result.implication = true;
    result.nonoverlapped =
        binary.getOperatorKind() ==
        semantic::SVAssertionBinaryOperator::NonOverlappedImplication;
    if (result.nonoverlapped) {
      bool futureInAntecedent = false;
      operands.front()->walk([&](semantic::SVCallExpressionOp call) {
        futureInAntecedent |=
            isGlobalFutureSampledFunction(call.getCalleeName());
      });
      if (futureInAntecedent)
        return failure();
    }
    return result;
  }

  FailureOr<FixedSequenceAlternatives> compiled =
      compileFixedSequenceAlternatives(property, clock);
  if (failed(compiled) || compiled->empty() ||
      !llvm::all_of(*compiled, isGlobalFutureOneCycleAlternative))
    return failure();
  result.property = std::move(*compiled);
  return result;
}

/// The ordinal of the argument bound to the local formal at `path` of `instance`.
static std::optional<uint64_t>
getLocalFormalArgument(semantic::SVAssertionInstanceExpressionOp instance,
                       StringRef path) {
  for (auto [ordinal, formal] :
       llvm::enumerate(instance.getArgumentFormalPaths()))
    if (cast<StringAttr>(formal).getValue() == path)
      return ordinal;
  return std::nullopt;
}

static FailureOr<Value> evaluateGlobalFutureBoolean(
    OpBuilder &builder, Location location, ArrayRef<FixedSequence> alternatives,
    llvm::function_ref<FailureOr<Value>(Operation *)> evaluatePredicate,
    llvm::function_ref<FailureOr<Value>(const FixedSequenceAge::CaseGuard &)>
        evaluateCaseGuard) {
  Value trueValue = arith::ConstantOp::create(
      builder, location, builder.getI1Type(), builder.getBoolAttr(true));
  Value falseValue = arith::ConstantOp::create(
      builder, location, builder.getI1Type(), builder.getBoolAttr(false));
  Value result = falseValue;
  for (const FixedSequence &alternative : alternatives) {
    const FixedSequenceAge &age = alternative.ages.front();
    Value term = trueValue;
    auto applyPredicate = [&](Operation *predicate,
                              bool negated) -> LogicalResult {
      FailureOr<Value> truth = evaluatePredicate(predicate);
      if (failed(truth))
        return failure();
      Value selected = *truth;
      if (negated)
        selected =
            arith::XOrIOp::create(builder, location, selected, trueValue);
      term = arith::AndIOp::create(builder, location, term, selected);
      return success();
    };
    for (Operation *predicate : age.predicates)
      if (failed(applyPredicate(predicate, false)))
        return failure();
    for (Operation *predicate : age.negatedPredicates)
      if (failed(applyPredicate(predicate, true)))
        return failure();
    for (const FixedSequenceAge::CaseGuard &guard : age.caseGuards) {
      FailureOr<Value> matched = evaluateCaseGuard(guard);
      if (failed(matched))
        return failure();
      Value selected = *matched;
      if (guard.negated)
        selected =
            arith::XOrIOp::create(builder, location, selected, trueValue);
      term = arith::AndIOp::create(builder, location, term, selected);
    }
    result = arith::OrIOp::create(builder, location, result, term);
  }
  return result;
}

LogicalResult UnitLowering::lowerGlobalFutureAssertionResolver(
    semantic::SVConcurrentAssertionStatementOp op) {
  Location location = getSemanticLocation(op);
  SmallVector<Operation *> children = getChildren(op);
  size_t prefix = 0;
  if (op.getHasDefaultDisable()) {
    if (children.empty())
      return op.emitError("missing resolved default disable expression"),
             failure();
    ++prefix;
  }
  Operation *contextualClock = nullptr;
  if (op.getHasContextualClock().value_or(false)) {
    if (prefix >= children.size())
      return op.emitError("missing resolved contextual clock event"), failure();
    contextualClock = children[prefix++];
  }
  Operation *defaultClock = nullptr;
  if (op.getDefaultClockingSymbolAttr()) {
    if (prefix >= children.size())
      return op.emitError("missing resolved default clock event"), failure();
    defaultClock = children[prefix++];
  }
  size_t actionCount = static_cast<size_t>(op.getHasPassAction()) +
                       static_cast<size_t>(op.getHasFailAction());
  if (children.size() != prefix + 1 + actionCount)
    return op.emitError("malformed global-future assertion inventory"),
           failure();

  Operation *property = unwrapAssertionInstance(children[prefix]);
  Operation *clock = contextualClock ? contextualClock : defaultClock;
  if (auto clocking =
          dyn_cast_or_null<semantic::SVClockingAssertionExprOp>(property)) {
    SmallVector<Operation *> clocked = getChildren(clocking);
    if (clocked.size() != 2)
      return clocking.emitError("malformed clocked assertion"), failure();
    clock = clocked.front();
    property = unwrapAssertionInstance(clocked.back());
  }
  if (auto disabled =
          dyn_cast_or_null<semantic::SVDisableIffAssertionExprOp>(property)) {
    SmallVector<Operation *> nested = getChildren(disabled);
    if (nested.size() != 2)
      return disabled.emitError("malformed disable iff assertion"), failure();
    property = unwrapAssertionInstance(nested.back());
  }
  if (!property || !clock)
    return op.emitError("global-future assertion has no resolved property "
                        "and assertion clock"),
           failure();

  SmallVector<semantic::SVCallExpressionOp> calls;
  property->walk([&](semantic::SVCallExpressionOp call) {
    if (isGlobalFutureSampledFunction(call.getCalleeName()))
      calls.push_back(call);
  });
  if (calls.empty())
    return op.emitError("global-future resolver has no future function"),
           failure();

  auto firstPath =
      calls.front()->getAttrOfType<StringAttr>(clockingEventPathAttrName);
  auto firstSymbol =
      calls.front()->getAttrOfType<SymbolRefAttr>(clockingEventSymbolAttrName);
  auto firstEdge = calls.front()->getAttrOfType<semantic::EdgeKindAttr>(
      clockingEventEdgeAttrName);
  if (!calls.front()->hasAttr(clockingBlockEventAttrName) || !firstPath ||
      !firstSymbol || !firstEdge ||
      calls.front()->hasAttr(clockingEventHasIffAttrName) ||
      calls.front()->hasAttr(clockingEventListAttrName) ||
      calls.front()->hasAttr(clockingEventMonitorRequiredAttrName))
    return emitError(getSemanticLocation(calls.front()))
               << "global-future sampled values currently require one direct "
                  "global clock signal without iff",
           failure();
  for (semantic::SVCallExpressionOp call : calls) {
    SmallVector<Operation *> arguments = getChildren(call);
    if (call.getArgumentCount() != 1 || arguments.size() != 1)
      return call.emitError("requires exactly one argument"), failure();
    for (Operation *ancestor = call->getParentOp(); ancestor != property;
         ancestor = ancestor->getParentOp())
      if (auto parent = dyn_cast<semantic::SVCallExpressionOp>(ancestor);
          parent && isGlobalFutureSampledFunction(parent.getCalleeName()))
        return call.emitError(
                   "global-future sampled functions cannot be nested"),
               failure();
    auto path = call->getAttrOfType<StringAttr>(clockingEventPathAttrName);
    auto symbol =
        call->getAttrOfType<SymbolRefAttr>(clockingEventSymbolAttrName);
    auto edge =
        call->getAttrOfType<semantic::EdgeKindAttr>(clockingEventEdgeAttrName);
    if (!path || !symbol || !edge || path != firstPath ||
        symbol != firstSymbol || edge != firstEdge)
      return call.emitError(
                 "global-future calls in one assertion must resolve to the "
                 "same global clock"),
             failure();
  }

  FailureOr<GlobalFuturePropertyPlan> plan =
      compileGlobalFutureProperty(property, clock);
  if (failed(plan))
    return emitError(getSemanticLocation(property))
               << "global-future sampled values currently require a "
                  "one-cycle Boolean property/sequence or implication "
                  "with a one-cycle consequent and no match items",
           failure();

  FailureOr<Value> watched = lowerReferencedValue(
      calls.front(), firstPath.getValue(), /*lvalue=*/true);
  if (failed(watched))
    return failure();
  Block *resolve = addBlock();
  auto suspend = sim::SimSuspendEdgeOp::create(
      builder, location, static_cast<sim::EdgeKind>(firstEdge.getValue()),
      *watched, ValueRange{}, schedule::ContinuationSiteAttr{},
      sim::EventRegionAttr::get(function.getContext(),
                                sim::EventRegion::Reactive),
      resolve);
  sim::mark<sim::metadata::GlobalFutureWait>(suspend);
  setCurrent(resolve);

  auto evaluateAlternatives = [&](ArrayRef<FixedSequence> alternatives) {
    return evaluateGlobalFutureBoolean(
        builder, location, alternatives,
        [&](Operation *predicate) -> FailureOr<Value> {
          FailureOr<Value> value = lowerExpression(predicate);
          if (failed(value))
            return failure();
          return truthValue(*value, getSemanticLocation(predicate));
        },
        [&](const FixedSequenceAge::CaseGuard &guard) -> FailureOr<Value> {
          FailureOr<Value> selector = lowerExpression(guard.selector);
          if (failed(selector))
            return failure();
          return lowerCaseLabel(*selector, selector->getType(), guard.selector,
                                guard.label, semantic::SVCaseCondition::Normal);
        });
  };
  Value trueValue = arith::ConstantOp::create(
      builder, location, builder.getI1Type(), builder.getBoolAttr(true));

  FailureOr<Value> passed = failure();
  if (values.contains(globalFutureVacuousCapture)) {
    passed = trueValue;
  } else if (plan->nonoverlapped) {
    passed = evaluateAlternatives(plan->consequent);
  } else if (plan->implication) {
    FailureOr<Value> antecedent = evaluateAlternatives(plan->antecedent);
    FailureOr<Value> consequent = evaluateAlternatives(plan->consequent);
    if (failed(antecedent) || failed(consequent))
      return failure();
    Value notAntecedent =
        arith::XOrIOp::create(builder, location, *antecedent, trueValue);
    passed = arith::OrIOp::create(builder, location, notAntecedent, *consequent)
                 .getResult();
  } else {
    passed = evaluateAlternatives(plan->property);
  }
  if (failed(passed))
    return failure();

  Block *pass = addBlock();
  Block *fail = addBlock();
  Block *done = addBlock();
  cf::CondBranchOp::create(builder, location, *passed, pass, ValueRange{}, fail,
                           ValueRange{});
  size_t actionBase = prefix + 1;
  setCurrent(pass);
  emitAssertionCoverageHit(op, location);
  if (op.getHasPassAction() && failed(lowerStatement(children[actionBase])))
    return failure();
  emitBranch(done);
  setCurrent(fail);
  if (op.getHasFailAction()) {
    if (failed(lowerStatement(
            children[actionBase + static_cast<size_t>(op.getHasPassAction())])))
      return failure();
  } else if ((op.getAssertionKind() == semantic::SVAssertionKind::Assert ||
              op.getAssertionKind() == semantic::SVAssertionKind::Assume) &&
             failed(emitDefaultAssertionFailure(op, location,
                                                "concurrent assertion"))) {
    return failure();
  }
  emitBranch(done);
  setCurrent(done);
  sim::SimReturnOp::create(builder, location, ValueRange{});
  sim::mark<sim::metadata::GlobalFutureResolver>(function);
  ::talos::schedule::set<::talos::schedule::Field::DetachedControls>(
      function, builder.getUnitAttr());
  function->setAttr(
      "home_region",
      sim::EventRegionAttr::get(function.getContext(), monitorHomeRegion));
  return success();
}

/// Diagnostics of one thread, held until it is known whether they stand.
class CapturedDiagnostics {
public:
  explicit CapturedDiagnostics(MLIRContext *context)
      : owner(std::this_thread::get_id()),
        handler(context, [this](Diagnostic &diagnostic) -> LogicalResult {
          if (std::this_thread::get_id() != owner)
            return failure();
          if (diagnostic.getSeverity() == DiagnosticSeverity::Error)
            errors.emplace_back(diagnostic.getLocation(), diagnostic.str());
          return success();
        }) {}
  SmallVector<std::pair<Location, std::string>> errors;

private:
  std::thread::id owner;
  ScopedDiagnosticHandler handler;
};

LogicalResult UnitLowering::lowerConcurrentAssertion(
    semantic::SVConcurrentAssertionStatementOp op) {
  // IEEE 1800-2023 16.13.6, F.6.1: `.triggered` is true on the tick of the end
  // point, whichever order the monitors of one Observed region run in, and end
  // points are detected there. A reader wakes in the iteration of the Reactive
  // region set after an Observed region, even when a program drives its clock.
  // Reading sampled values and reporting through action blocks, which the
  // Reactive region runs anyway, it loses nothing there. The method of a named
  // event (15.5.3) has no end point to wait for.
  bool readsEndPoint = false;
  op->walk([&](semantic::SVCallExpressionOp call) {
    if (!call.getIsSystemCall() || call.getCalleeName() != "triggered" ||
        call.getArgumentCount() != 1)
      return;
    readsEndPoint |= isa<semantic::SVAssertionInstanceExpressionOp>(
        getChildren(call).front());
  });
  // A checker formal or a property formal of type `logic` reads a `bit` actual
  // through a conversion, whose edges are the edges of the actual (9.4.2).
  op->walk([](semantic::SVSignalEventControlOp event) {
    SmallVector<Operation *> children = getChildren(event);
    auto conversion =
        children.empty()
            ? semantic::SVConversionExpressionOp{}
            : dyn_cast<semantic::SVConversionExpressionOp>(children.front());
    if (!conversion)
      return;
    Operation *operand = getChildren(conversion).front();
    auto integralType = [](Operation *expression) {
      auto type = expression->getAttrOfType<TypeAttr>("semantic_type");
      return type ? dyn_cast<semantic::IntegralType>(type.getValue())
                  : semantic::IntegralType{};
    };
    auto to = integralType(conversion);
    auto from = integralType(operand);
    if (!to || !from || to.getWidth() != from.getWidth() ||
        (from.getIsFourState() && !to.getIsFourState()))
      return;
    operand->moveBefore(conversion);
    conversion.erase();
  });
  llvm::SaveAndRestore<sim::EventRegion> homeRegion(
      monitorHomeRegion,
      readsEndPoint ? sim::EventRegion::Reactive : sim::EventRegion::Observed);
  llvm::SaveAndRestore<sim::EventRegion> resumeRegion(
      monitorResumeRegion, readsEndPoint ? sim::EventRegion::PostObserved
                                         : sim::EventRegion::Observed);
  // The bounded monitor stays the first choice for every property it accepts,
  // so its cost and behavior do not change. A candidate it rejects, with nothing
  // of it kept, runs through the automaton. If that rejects it too, the monitor's
  // diagnostics stand.
  SmallVector<Operation *> children = getChildren(op);
  size_t propertyIndex =
      static_cast<size_t>(op.getHasDefaultDisable()) +
      static_cast<size_t>(op.getHasContextualClock().value_or(false)) +
      static_cast<size_t>(static_cast<bool>(op.getDefaultClockingSymbolAttr()));
  if (propertyIndex >= children.size() ||
      op.getIsProcedural().value_or(false) ||
      op.getAssertionKind() == semantic::SVAssertionKind::Expect ||
      op.getAssertionKind() == semantic::SVAssertionKind::CoverSequence ||
      !needsPropertyAutomaton(children[propertyIndex]))
    return lowerConcurrentAssertionImpl(op, /*useAutomaton=*/false);

  Block *startBlock = builder.getInsertionBlock();
  Operation *lastInBlock = startBlock->empty() ? nullptr : &startBlock->back();
  Block *lastBlock = &function.getBody().back();
  Operation *beforeFunction = function->getPrevNode();
  DictionaryAttr attributes = function->getAttrDictionary();
  SmallVector<std::pair<Location, std::string>> boundedErrors;
  {
    CapturedDiagnostics captured(op.getContext());
    if (succeeded(lowerConcurrentAssertionImpl(op, /*useAutomaton=*/false)))
      return success();
    boundedErrors = std::move(captured.errors);
  }

  // Everything the failed attempt built: blocks, the tail of the block it
  // started in, and functions it outlined ahead of this one.
  SmallVector<Block *> addedBlocks;
  for (Block *block = lastBlock->getNextNode(); block; block = block->getNextNode())
    addedBlocks.push_back(block);
  SmallVector<Operation *> addedOperations;
  for (Operation *added = lastInBlock ? lastInBlock->getNextNode()
                                      : (startBlock->empty() ? nullptr
                                                             : &startBlock->front());
       added; added = added->getNextNode())
    addedOperations.push_back(added);
  for (Operation *added : llvm::reverse(addedOperations))
    added->dropAllReferences();
  for (Block *block : addedBlocks)
    for (Operation &added : *block)
      added.dropAllReferences();
  for (Block *block : addedBlocks)
    block->dropAllDefinedValueUses();
  for (Operation *added : llvm::reverse(addedOperations)) {
    added->dropAllUses();
    added->erase();
  }
  for (Block *block : llvm::reverse(addedBlocks))
    block->erase();
  for (Operation *outlined = beforeFunction ? beforeFunction->getNextNode()
                                            : &function->getBlock()->front();
       outlined != function.getOperation();) {
    Operation *next = outlined->getNextNode();
    outlined->erase();
    outlined = next;
  }
  function->setAttrs(attributes);
  setCurrent(startBlock);

  {
    CapturedDiagnostics captured(op.getContext());
    if (succeeded(lowerConcurrentAssertionImpl(op, /*useAutomaton=*/true)))
      return success();
  }
  for (const auto &[at, message] : boundedErrors)
    emitError(at) << message;
  return failure();
}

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

  LogicalResult run();

private:
  UnitLowering &unit;
  // The UnitLowering state the lowering reads and writes, by its own names.
  sim::SimFuncOp &function;
  OpBuilder &builder;
  llvm::DenseMap<Operation *, Value> &expressionCaptures;
  Value &proceduralAssertionEpoch;
  llvm::SmallPtrSet<Operation *, 2> &nonFlushingSuspensions;
  llvm::DenseMap<Operation *, StringRef> &proceduralAssertionLabels;
  llvm::StringMap<Value> &values;
  llvm::StringMap<Value> &lvalues;
  llvm::StringMap<uint64_t> &descriptorIDs;
  Operation *&activeSampledClock;
  bool &sampleAssertionValues;
  sim::EventRegion &monitorHomeRegion;
  sim::EventRegion &monitorResumeRegion;
  bool &conditionalAssertionEvaluation;
  uint64_t &nextForkOrdinal;
  // The statement being lowered.
  semantic::SVConcurrentAssertionStatementOp op;
  bool useAutomaton;

  // The statement.
  Location location;
  SmallVector<Operation *> children;

  void emitEvaluationCoverageHit(Value enabled = {});

  // The property automaton, and the stub that stands in for the property it
  // executes.
  std::optional<PropertyAutomaton> automaton;
  Operation *automatonProperty = nullptr;
  Operation *automatonStub = nullptr;
  std::unique_ptr<Block> automatonHolder;

  // The statement kind, its reports and the procedural epoch.
  bool proceduralAttempt;
  bool proceduralStatement;
  Value proceduralEpochCurrent;

  // Whether the statement is an expect, and whether this is its monitor.
  bool expect;
  bool expectMonitor;

  // Assertion and action control, disable, clocks, local instances and global
  // future calls.
  bool cover;
  bool coverSequence;
  bool assertion;
  bool observable;
  IntegerAttr assertionControlID;
  bool attemptControlled;
  bool killControlled;
  bool actionControlled;
  size_t prefix = 0;
  Operation *disable = nullptr;
  // The outermost instance owns the monitor's locals. A nested instance's local
  // formals alias the locals of the outer instance that are their actuals.
  semantic::SVAssertionInstanceExpressionOp localInstance;
  SmallVector<semantic::SVAssertionInstanceExpressionOp> nestedLocalInstances;
  bool localMonitor;
  Operation *property;
  Operation *clock;
  bool clockEventList = false;
  SmallVector<semantic::SVCallExpressionOp> globalFutureCalls;

  Value queryAttemptEnabled();
  Value queryAttemptEnabledForCoverage();
  void ensureAttemptEnabled(Value &enabled);
  Value gateNewAttempt(Value candidate, Value enabled);
  Value queryActionState();
  Value gateActionPermission(Value condition, Value enabled,
                             bool reportedPassed, bool vacuous);
  Value gateActionResult(Value condition, Value actionState,
                         bool reportedPassed, bool vacuous);
  Value
  makeDisableActor(sim::SimDesignOp design, Operation *disable,
                   sim::SimObserverBindOp disableObserverBinding,
                   Value initialDisable, StringRef role, sim::EventRegion home,
                   ArrayRef<Value> extra,
                   llvm::function_ref<void(OpBuilder &, Block &)> onTransition);

  // The property: abort, negation, strengths, implication, sequences,
  // persistent forms and match calls.
  semantic::SVAbortAssertionExprOp abort;
  Operation *abortCondition = nullptr;
  // Distinguish abort(not(P)) from not(abort(P)).  Both retain the same
  // monitor for P, but only the latter negates the result forced by the abort
  // condition itself.
  bool temporalNegationOutsideAbort = false;
  semantic::SVUnaryAssertionExprOp temporalNegation;
  semantic::SVStrongWeakAssertionExprOp endStrength;
  std::optional<bool> explicitConsequentEndStrong;
  Operation *endStrengthSource;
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
  Operation *sequenceCompletionSource;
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
    SmallVector<Value> captures;
    Location location;
  };

  bool usesWeakSequenceCompletion();
  LogicalResult scheduleMatchCalls(ArrayRef<OutlinedMatchCall> calls,
                                   uint64_t node);
  FailureOr<OutlinedMatchCall>
  outlineSampledMatchCall(semantic::SVCallExpressionOp call, uint64_t node,
                          llvm::function_ref<bool(StringRef)> isLocal);

  // Monitor state, disable observers and reports.
  Type stateType;
  Value zero;
  Value killEpochStorage;
  bool persistentStateOwner;
  Value stateStorage;
  SmallVector<Value, 3> attemptActionStateStorages;
  SmallVector<Value, 4> fixedStateStorages;
  Value windowLive;
  SmallVector<SmallVector<Value>> windowHistories;
  SmallVector<Value> automatonCounts, automatonNextCounts;
  Value automatonPassesAtEnd, automatonFailsAtEnd;
  Value disableEpoch;
  Value initialDisable;
  sim::SimObserverBindOp disableObserverBinding;
  sim::SimDesignOp disableDesign;
  struct ReportCallback {
    sim::SimFuncOp function;
    SmallVector<Value> captures;
    Location location;
  };
  std::optional<ReportCallback> passReport;
  std::optional<ReportCallback> failReport;
  uint64_t node;

  Value countNewAttempt(Value enabled);
  Value automatonRef();
  void guardReactiveCallback(sim::SimFuncOp evaluator,
                             SmallVectorImpl<Value> &captures,
                             Location callbackLocation,
                             StringRef killEpochAttr);
  SmallVector<Value>
  materializeReactiveCallbackCaptures(ArrayRef<Value> callbackCaptures,
                                      Location callbackLocation);
  LogicalResult outlineDisableObserver(ArrayRef<Value> stateStorages);
  LogicalResult cancelDisabledSample(Block *wait,
                                     ArrayRef<Value> stateStorages);
  LogicalResult cancelKilledSample(ArrayRef<Value> stateStorages,
                                   ArrayRef<Value> queues = {});
  void scheduleReportedResult(bool passed);
  void scheduleResult(bool passed);

  // Result scheduling, persistent attempts and aborts, and end-of-simulation
  // reports.
  struct PersistentAbortPlan {
    FlatSymbolRefAttr dispatcher;
    SmallVector<Value> operands;
  };

  bool shouldScheduleReportedResult(bool passed);
  bool shouldScheduleResult(bool operandPassed);
  void scheduleCount(Value count, bool passed);
  Value computePersistentAttemptCount(Value attemptEnabled,
                                      Value antecedentTruth,
                                      Value handoffStorage);
  LogicalResult outlineCountedEndOfSimulation(ArrayRef<Value> countStorages,
                                              ArrayRef<Value> bitsetStorages,
                                              bool passed,
                                              StringRef identityTag,
                                              Operation *source);
  FailureOr<std::optional<PersistentAbortPlan>>
  preparePersistentAbort(ArrayRef<Value> countStorages,
                         ArrayRef<Value> bitsetStorages);
  LogicalResult
  abortPersistentSample(Block *wait,
                        const std::optional<PersistentAbortPlan> &plan,
                        Value currentAttemptCount);
  LogicalResult outlineEndOfSimulationReports(
      ArrayRef<Value> liveStateStorages, size_t horizon, size_t firstLiveAge,
      std::optional<bool> operandStrongOverride,
      std::optional<bool> completionPassedOverride = std::nullopt,
      StringRef identitySuffix = {}, ArrayRef<Value> actionStateStorages = {},
      Value pendingCount = {});

  // Local variables and match items.
  struct LocalState {
    std::string path;
    Type type;
    Operation *initializer = nullptr;
  };
  SmallVector<LocalState> locals;
  llvm::StringMap<unsigned> localIndices;
  SmallVector<std::pair<std::string, unsigned>> localAliases;

  LogicalResult prepareAssertionLocals();

  // Local bindings.
  void bindLocals(ArrayRef<Value> localValues);
  FailureOr<SmallVector<Value>> initializeLocals();
  FailureOr<SmallVector<Value>> applyMatchItems(ArrayRef<Operation *> items,
                                                SmallVector<Value> localValues);
};

void ConcurrentAssertionLowering::emitEvaluationCoverageHit(Value enabled) {
  auto point = cov::get<cov::LinePointIndex>(op);
  if (!point)
    return;
  Value context = function.getBody().front().getArgument(0);
  if (!enabled)
    enabled = arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                        builder.getBoolAttr(true));
  sim::SimCoveragePointHitOp::create(builder, location, context, enabled,
                                     point);
}

Value ConcurrentAssertionLowering::queryAttemptEnabled() {
  if (!attemptControlled)
    return {};
  Value context = function.getBody().front().getArgument(0);
  auto enabled = sim::SimAssertionEnabledOp::create(
      builder, location, builder.getI1Type(), context, assertionControlID);
  sim::mark<sim::metadata::ConcurrentAttemptEnable>(enabled);
  return enabled;
}

Value ConcurrentAssertionLowering::queryAttemptEnabledForCoverage() {
  if (!cov::has<cov::LinePointIndex>(op))
    return {};
  return queryAttemptEnabled();
}

void ConcurrentAssertionLowering::ensureAttemptEnabled(Value &enabled) {
  if (!enabled)
    enabled = queryAttemptEnabled();
}

Value ConcurrentAssertionLowering::gateNewAttempt(Value candidate,
                                                  Value enabled) {
  if (!enabled)
    return candidate;
  auto gated = arith::AndIOp::create(builder, location, candidate, enabled);
  sim::mark<sim::metadata::ConcurrentAttemptStart>(gated);
  return gated;
}

Value ConcurrentAssertionLowering::queryActionState() {
  if (!actionControlled)
    return {};
  Value context = function.getBody().front().getArgument(0);
  auto state = sim::SimAssertionActionStateOp::create(
      builder, location, builder.getI32Type(), context, assertionControlID);
  sim::mark<sim::metadata::ConcurrentAttemptActionState>(state);
  return state;
}

Value ConcurrentAssertionLowering::gateActionPermission(Value condition,
                                                        Value enabled,
                                                        bool reportedPassed,
                                                        bool vacuous) {
  if (!enabled)
    return condition;
  auto gated = arith::AndIOp::create(builder, location, condition, enabled);
  sim::mark<sim::metadata::ConcurrentActionControl>(gated);
  sim::set<sim::metadata::ConcurrentActionClass>(
      gated, builder.getStringAttr(
                 reportedPassed ? (vacuous ? "vacuous-pass" : "nonvacuous-pass")
                                : "fail"));
  return gated;
}

Value ConcurrentAssertionLowering::gateActionResult(Value condition,
                                                    Value actionState,
                                                    bool reportedPassed,
                                                    bool vacuous) {
  if (!actionState)
    return condition;
  int32_t mask = reportedPassed ? (vacuous ? 2 : 1) : 4;
  Value selected = arith::AndIOp::create(
      builder, location, actionState,
      arith::ConstantOp::create(builder, location, builder.getI32Type(),
                                builder.getI32IntegerAttr(mask)));
  Value enabled = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::ne, selected,
      arith::ConstantOp::create(builder, location, builder.getI32Type(),
                                builder.getI32IntegerAttr(0)));
  return gateActionPermission(condition, enabled, reportedPassed, vacuous);
}

Value ConcurrentAssertionLowering::makeDisableActor(
    sim::SimDesignOp design, Operation *disable,
    sim::SimObserverBindOp disableObserverBinding, Value initialDisable,
    StringRef role, sim::EventRegion home, ArrayRef<Value> extra,
    llvm::function_ref<void(OpBuilder &, Block &)> onTransition) {
  auto nodeAttr = op->getAttrOfType<IntegerAttr>("node_id");
  uint64_t node = nodeAttr ? nodeAttr.getValue().getZExtValue() : 0;
  uint64_t scopeID = 0;
  std::string parentHierarchy = function.getSymName().str();
  uint64_t parentID = function.getCodeUnitId().value_or(0);
  for (sim::SimCodeUnitDeclOp declaration :
       design.getBody().front().getOps<sim::SimCodeUnitDeclOp>()) {
    if (declaration.getId() != parentID)
      continue;
    scopeID = declaration.getScopeId();
    parentHierarchy = declaration.getHierarchicalName().str();
    break;
  }
  Value context = function.getBody().front().getArgument(0);
  std::string symbol =
      (function.getSymName() + ".$concurrent_" + role + "." + Twine(node))
          .str();
  std::string identity = (function.getSymName() + ".$concurrent_disable_" +
                          role + "." + Twine(node))
                             .str();
  uint64_t codeUnitID = stableCodeUnitID(identity);
  std::string hierarchy = (Twine(parentHierarchy) + ".$concurrent_disable_" +
                           role + "." + Twine(node))
                              .str();
  SmallVector<Value> captures{context};
  llvm::append_range(captures, disableObserverBinding.getValues());
  unsigned initialDisableIndex = captures.size();
  captures.push_back(initialDisable);
  llvm::append_range(captures, extra);

  SmallVector<Type> inputs;
  SmallVector<DictionaryAttr> argumentAttrs;
  for (auto [index, capture] : llvm::enumerate(captures)) {
    inputs.push_back(capture.getType());
    SmallVector<NamedAttribute> metadata;
    if (auto argument = dyn_cast<BlockArgument>(capture);
        argument && argument.getOwner() == &function.getBody().front()) {
      if (DictionaryAttr source =
              function.getArgAttrDict(argument.getArgNumber()))
        llvm::append_range(metadata, source);
    }
    if (metadata.empty())
      metadata.push_back(
          sim::named<sim::metadata::CaptureKind>(sim::CaptureKindAttr::get(
              function.getContext(), index == 0 ? sim::CaptureKind::Context
                                                : sim::CaptureKind::Formal)));
    if (isa<sim::RefType>(capture.getType()) &&
        !isStaticallyAllocatedOverrideTarget(capture))
      metadata.push_back(sim::named<sim::metadata::AutomaticReferenceCapture>(
          builder.getUnitAttr()));
    argumentAttrs.push_back(builder.getDictionaryAttr(metadata));
  }

  OpBuilder outlineBuilder(function);
  outlineBuilder.setInsertionPoint(function);
  sim::SimCodeUnitDeclOp::create(
      outlineBuilder, getSemanticLocation(disable), codeUnitID, scopeID,
      sim::EntryKind::Fork, outlineBuilder.getStringAttr(hierarchy),
      outlineBuilder.getStringAttr("concurrent assertion disable observer"),
      outlineBuilder.getUnitAttr());
  SmallVector<NamedAttribute> attributes{
      sim::named<sim::metadata::Bindings>(outlineBuilder.getArrayAttr({})),
      outlineBuilder.getNamedAttr("code_unit_id",
                                  outlineBuilder.getI64IntegerAttr(codeUnitID)),
      outlineBuilder.getNamedAttr("internal", outlineBuilder.getUnitAttr()),
      outlineBuilder.getNamedAttr(
          "home_region",
          sim::EventRegionAttr::get(function.getContext(), home)),
      outlineBuilder.getNamedAttr(
          "domain", sim::ExecutionDomainAttr::get(
                        function.getContext(), sim::ExecutionDomain::Design)),
      sim::named<sim::metadata::HierarchicalName>(
          outlineBuilder.getStringAttr(hierarchy)),
  };
  sim::SimFuncOp actor = sim::SimFuncOp::create(
      outlineBuilder, getSemanticLocation(disable), symbol,
      FunctionType::get(function.getContext(), inputs, TypeRange{}),
      sim::EntryKind::Fork, attributes, argumentAttrs);
  SymbolTable::setSymbolVisibility(actor, SymbolTable::Visibility::Private);
  ::talos::schedule::set<::talos::schedule::Field::ConcurrentCancel>(
      actor, builder.getUnitAttr());
  ::talos::schedule::set<::talos::schedule::Field::DetachedControls>(
      actor, builder.getUnitAttr());
  ::talos::schedule::set<::talos::schedule::Field::PrioritySignalResume>(
      actor, builder.getUnitAttr());

  Block &entry = actor.getBody().front();
  Block *waitDisable = new Block;
  Block *transition = new Block;
  waitDisable->addArgument(builder.getI1Type(), getSemanticLocation(disable));
  actor.getBody().push_back(waitDisable);
  actor.getBody().push_back(transition);
  OpBuilder entryBuilder = OpBuilder::atBlockEnd(&entry);
  cf::BranchOp::create(entryBuilder, getSemanticLocation(disable), waitDisable,
                       ValueRange{entry.getArgument(initialDisableIndex)});

  OpBuilder waitBuilder = OpBuilder::atBlockEnd(waitDisable);
  SmallVector<Value> reboundValues;
  for (unsigned index = 1; index != initialDisableIndex; ++index)
    reboundValues.push_back(entry.getArgument(index));
  auto reboundObserver = sim::SimObserverBindOp::create(
      waitBuilder, getSemanticLocation(disable),
      disableObserverBinding.getResult().getType(),
      disableObserverBinding.getEvaluatorAttr(), reboundValues,
      disableObserverBinding.getCaptureCountAttr());
  SmallVector<Value> observed{reboundObserver.getResult(),
                              waitDisable->getArgument(0)};
  auto wait = sim::SimSuspendObserveOp::create(
      waitBuilder, getSemanticLocation(disable), observed, 0,
      ArrayRef<int32_t>{static_cast<int32_t>(sim::EdgeKind::Posedge)},
      ArrayRef<int32_t>{-1}, schedule::ContinuationSiteAttr{},
      sim::EventRegionAttr::get(function.getContext(), home), transition);
  ::talos::schedule::set<::talos::schedule::Field::ConcurrentCancelLevelTrue>(
      wait, builder.getUnitAttr());

  OpBuilder transitionBuilder = OpBuilder::atBlockEnd(transition);
  onTransition(transitionBuilder, entry);
  Value currentTrue =
      arith::ConstantOp::create(transitionBuilder, getSemanticLocation(disable),
                                builder.getI1Type(), builder.getBoolAttr(true));
  cf::BranchOp::create(transitionBuilder, getSemanticLocation(disable),
                       waitDisable, ValueRange{currentTrue});

  SmallVector<Value> spawned(captures);
  return sim::SimSpawnOp::create(builder, getSemanticLocation(disable),
                                 actor.getSymNameAttr(), spawned, ArrayAttr{},
                                 ArrayAttr{})
      .getResult();
}

bool ConcurrentAssertionLowering::usesWeakSequenceCompletion() {
  if (explicitConsequentEndStrong)
    return !*explicitConsequentEndStrong;
  if (endStrength)
    return endStrength.getStrength() == semantic::SVAssertionStrength::Weak;
  return assertion;
}

LogicalResult ConcurrentAssertionLowering::scheduleMatchCalls(
    ArrayRef<OutlinedMatchCall> calls, uint64_t node) {
  if (calls.empty())
    return success();
  if (calls.size() == 1) {
    sim::SimSpawnOp::create(builder, calls.front().location,
                            cast<StringAttr>(calls.front().function->getAttr(
                                SymbolTable::getSymbolAttrName())),
                            calls.front().captures, ArrayAttr{}, ArrayAttr{});
    return success();
  }

  // IEEE 1800-2023 16.11 (LRM 28568–28571) requires endpoint calls to run
  // in source order, while assertion evaluation itself does not wait for
  // them. A detached coordinator serializes the outlined Reactive calls.
  Value context = calls.front().captures.front();
  SmallVector<Type> inputs{context.getType()};
  SmallVector<Value> captures{context};
  SmallVector<DictionaryAttr> argumentAttrs{
      captureMetadata(builder, sim::CaptureKind::Context)};
  SmallVector<unsigned> callArgumentStarts;
  for (const OutlinedMatchCall &call : calls) {
    assert(!call.captures.empty() && call.captures.front() == context &&
           "match-call actors must share their monitor context");
    callArgumentStarts.push_back(inputs.size());
    for (Value capture : ArrayRef(call.captures).drop_front()) {
      inputs.push_back(capture.getType());
      captures.push_back(capture);
      DictionaryAttr baseMetadata =
          captureMetadata(builder, sim::CaptureKind::Formal);
      SmallVector<NamedAttribute> metadata(baseMetadata.begin(),
                                           baseMetadata.end());
      if (isa<sim::RefType>(capture.getType()))
        metadata.push_back(sim::named<sim::metadata::AutomaticReferenceCapture>(
            builder.getUnitAttr()));
      argumentAttrs.push_back(builder.getDictionaryAttr(metadata));
    }
  }

  uint64_t occurrence = nextForkOrdinal++;
  std::string identity = (function.getSymName() + ".$concurrent_match_chain." +
                          Twine(node) + "." + Twine(occurrence))
                             .str();
  uint64_t codeUnitID = stableCodeUnitID(identity);
  uint64_t parentID = function.getCodeUnitId().value_or(0);
  uint64_t scopeID = 0;
  std::string parentHierarchy = function.getSymName().str();
  auto design = function->getParentOfType<sim::SimDesignOp>();
  if (!design)
    return function.emitError(
        "ordered assertion match calls require a simulation design");
  for (sim::SimCodeUnitDeclOp declaration :
       design.getBody().front().getOps<sim::SimCodeUnitDeclOp>()) {
    if (declaration.getId() != parentID)
      continue;
    scopeID = declaration.getScopeId();
    parentHierarchy = declaration.getHierarchicalName().str();
    break;
  }
  std::string hierarchy =
      (Twine(parentHierarchy) + ".$concurrent_match_chain." + Twine(occurrence))
          .str();

  OpBuilder outlineBuilder(function);
  outlineBuilder.setInsertionPoint(function);
  sim::SimCodeUnitDeclOp::create(
      outlineBuilder, calls.front().location, codeUnitID, scopeID,
      sim::EntryKind::Fork, outlineBuilder.getStringAttr(hierarchy),
      outlineBuilder.getStringAttr("ordered assertion match calls"),
      outlineBuilder.getUnitAttr());
  SmallVector<NamedAttribute> attributes{
      outlineBuilder.getNamedAttr("code_unit_id",
                                  outlineBuilder.getI64IntegerAttr(codeUnitID)),
      outlineBuilder.getNamedAttr("internal", outlineBuilder.getUnitAttr()),
      outlineBuilder.getNamedAttr(
          "home_region", sim::EventRegionAttr::get(function.getContext(),
                                                   sim::EventRegion::Reactive)),
      outlineBuilder.getNamedAttr(
          "domain", sim::ExecutionDomainAttr::get(
                        function.getContext(), sim::ExecutionDomain::Design)),
      sim::named<sim::metadata::HierarchicalName>(
          outlineBuilder.getStringAttr(hierarchy)),
      sim::named<sim::metadata::ConcurrentMatchCallChain>(
          outlineBuilder.getUnitAttr()),
      ::talos::schedule::named<::talos::schedule::Field::DetachedControls>(
          outlineBuilder.getUnitAttr()),
  };
  auto coordinator = sim::SimFuncOp::create(
      outlineBuilder, calls.front().location,
      (function.getSymName() + ".$concurrent_match_chain." + Twine(occurrence))
          .str(),
      FunctionType::get(function.getContext(), inputs, TypeRange{}),
      sim::EntryKind::Fork, attributes, argumentAttrs);
  SymbolTable::setSymbolVisibility(coordinator,
                                   SymbolTable::Visibility::Private);

  Block *currentCall = &coordinator.getBody().front();
  for (auto [index, call] : llvm::enumerate(calls)) {
    OpBuilder callBuilder = OpBuilder::atBlockEnd(currentCall);
    SmallVector<Value> operands{coordinator.getArgument(0)};
    unsigned start = callArgumentStarts[index];
    unsigned count = call.captures.size() - 1;
    llvm::append_range(operands,
                       coordinator.getArguments().slice(start, count));
    Value process =
        sim::SimSpawnOp::create(callBuilder, call.location,
                                cast<StringAttr>(call.function->getAttr(
                                    SymbolTable::getSymbolAttrName())),
                                operands, ArrayAttr{}, ArrayAttr{});
    if (index + 1 == calls.size()) {
      sim::SimReturnOp::create(callBuilder, call.location, ValueRange{});
      break;
    }
    Block *nextCall = new Block();
    coordinator.getBody().push_back(nextCall);
    sim::SimSuspendAwaitOp::create(
        callBuilder, call.location, process, ValueRange{},
        schedule::ContinuationSiteAttr{},
        sim::EventRegionAttr::get(function.getContext(),
                                  sim::EventRegion::Reactive),
        nextCall);
    currentCall = nextCall;
  }
  sim::mark<sim::metadata::Lowered>(coordinator);
  sim::SimSpawnOp::create(builder, calls.front().location,
                          coordinator.getSymNameAttr(), captures, ArrayAttr{},
                          ArrayAttr{});
  return success();
}

FailureOr<ConcurrentAssertionLowering::OutlinedMatchCall>
ConcurrentAssertionLowering::outlineSampledMatchCall(
    semantic::SVCallExpressionOp call, uint64_t node,
    llvm::function_ref<bool(StringRef)> isLocal) {
  Operation *item = call.getOperation();
  if (call.getHasOutputArguments() || call.getHasThisClass())
    return emitError(getSemanticLocation(item))
               << "bounded assertion match calls require value-only "
                  "arguments and no implicit receiver",
           failure();
  SmallVector<std::pair<Operation *, Value>> sampledArguments;
  for (Operation *argument : getChildren(call)) {
    bool usesNonlocalValue = false;
    bool hasUnsupportedEvaluation = false;
    bool hasUnsampledStorage = false;
    argument->walk([&](Operation *nested) {
      if (isa<semantic::SVCallExpressionOp, semantic::SVAssignmentExpressionOp>(
              nested))
        hasUnsupportedEvaluation = true;
      if (auto unary = dyn_cast<semantic::SVUnaryExpressionOp>(nested)) {
        semantic::SVUnaryOperator kind = unary.getOperatorKind();
        hasUnsupportedEvaluation |=
            kind == semantic::SVUnaryOperator::Preincrement ||
            kind == semantic::SVUnaryOperator::Predecrement ||
            kind == semantic::SVUnaryOperator::Postincrement ||
            kind == semantic::SVUnaryOperator::Postdecrement;
      }
      StringRef path;
      if (auto named = dyn_cast<semantic::SVNamedValueExpressionOp>(nested)) {
        path = named.getReferencedPath();
        if (sim::has<sim::metadata::ClassField>(named))
          hasUnsupportedEvaluation = true;
      } else if (auto hierarchical =
                     dyn_cast<semantic::SVHierarchicalValueExpressionOp>(
                         nested)) {
        path = hierarchical.getReferencedPath();
      } else if (auto member =
                     dyn_cast<semantic::SVMemberAccessExpressionOp>(nested)) {
        path = member.getReferencedPath();
        if (sim::has<sim::metadata::ClassField>(member))
          hasUnsupportedEvaluation = true;
      }
      bool nonlocal = !path.empty() && !isLocal(path);
      usesNonlocalValue |= nonlocal;
      if (nonlocal) {
        FailureOr<Type> type = getNormalizedSemanticType(nested);
        hasUnsampledStorage |= failed(type) || !sim::getPackedWidth(*type);
      }
    });
    if (!usesNonlocalValue)
      continue;
    if (hasUnsupportedEvaluation)
      return emitError(getSemanticLocation(argument))
                 << "sampled nonlocal assertion match-call arguments "
                    "must be side-effect-free value expressions",
             failure();
    if (hasUnsampledStorage)
      return emitError(getSemanticLocation(argument))
                 << "sampled nonlocal assertion match-call arguments "
                    "currently require every referenced storage leaf "
                    "to have a fixed packed type",
             failure();
    FailureOr<Value> sampled = unit.lowerExpression(argument);
    if (failed(sampled))
      return failure();
    if (!sim::getPackedWidth((*sampled).getType()))
      return emitError(getSemanticLocation(argument))
                 << "sampled nonlocal assertion match-call arguments "
                    "must have a fixed packed value type",
             failure();
    sampledArguments.emplace_back(argument, *sampled);
  }
  auto itemNode = item->getAttrOfType<IntegerAttr>("node_id");
  uint64_t itemID = itemNode ? itemNode.getValue().getZExtValue() : 0;
  uint64_t occurrence = nextForkOrdinal;
  std::string identity =
      (function.getSymName() + ".$concurrent_match_call." + Twine(node) + "." +
       Twine(itemID) + "." + Twine(occurrence))
          .str();
  auto previousCodeUnit = sim::get<sim::metadata::ForkCodeUnitId>(item);
  sim::set<sim::metadata::ForkCodeUnitId>(
      item, builder.getI64IntegerAttr(stableCodeUnitID(identity)));
  FailureOr<std::pair<sim::SimFuncOp, SmallVector<Value>>> callback =
      unit.outlineForkBranch(item, node, 3 + static_cast<unsigned>(occurrence),
                             /*captureReferences=*/false, sampledArguments);
  if (previousCodeUnit)
    sim::set<sim::metadata::ForkCodeUnitId>(item, previousCodeUnit);
  else
    sim::remove<sim::metadata::ForkCodeUnitId>(item);
  if (failed(callback))
    return failure();
  callback->first->setAttr(
      "home_region", sim::EventRegionAttr::get(function.getContext(),
                                               sim::EventRegion::Reactive));
  callback->first->setAttr(
      "domain", sim::ExecutionDomainAttr::get(function.getContext(),
                                              sim::ExecutionDomain::Design));
  sim::mark<sim::metadata::ConcurrentMatchCall>(callback->first);
  ::talos::schedule::set<::talos::schedule::Field::DetachedControls>(
      callback->first, builder.getUnitAttr());
  return OutlinedMatchCall{callback->first, std::move(callback->second),
                           getSemanticLocation(item)};
}

Value ConcurrentAssertionLowering::countNewAttempt(Value enabled) {
  Value one = arith::ConstantOp::create(builder, location, stateType,
                                        builder.getI64IntegerAttr(1));
  if (!enabled)
    return one;
  auto count = arith::SelectOp::create(builder, location, enabled, one, zero);
  sim::mark<sim::metadata::ConcurrentAttemptStart>(count);
  return count;
}

Value ConcurrentAssertionLowering::automatonRef() {
  return sim::SimRefAllocOp::create(
      builder, location, sim::RefType::get(function.getContext(), stateType),
      zero);
}

void ConcurrentAssertionLowering::guardReactiveCallback(
    sim::SimFuncOp evaluator, SmallVectorImpl<Value> &captures,
    Location callbackLocation, StringRef killEpochAttr) {
  auto appendEpochArguments = [&](Value epochStorage, bool useControlEpoch) {
    SmallVector<Type> inputTypes(evaluator.getFunctionType().getInputs());
    inputTypes.push_back(epochStorage.getType());
    inputTypes.push_back(stateType);
    evaluator.setFunctionType(
        FunctionType::get(function.getContext(), inputTypes, TypeRange{}));
    Block &entry = evaluator.getBody().front();
    BlockArgument epochReference =
        entry.addArgument(epochStorage.getType(), callbackLocation);
    BlockArgument expectedEpoch =
        entry.addArgument(stateType, callbackLocation);
    SmallVector<Attribute> argumentAttrs;
    if (ArrayAttr attrs = evaluator.getArgAttrsAttr())
      llvm::append_range(argumentAttrs, attrs);
    while (argumentAttrs.size() + 2 < inputTypes.size())
      argumentAttrs.push_back(builder.getDictionaryAttr({}));
    argumentAttrs.push_back(builder.getDictionaryAttr({
        sim::named<sim::metadata::CaptureKind>(sim::CaptureKindAttr::get(
            function.getContext(), sim::CaptureKind::Formal)),
        sim::named<sim::metadata::AutomaticReferenceCapture>(
            builder.getUnitAttr()),
    }));
    argumentAttrs.push_back(builder.getDictionaryAttr(
        {sim::named<sim::metadata::CaptureKind>(sim::CaptureKindAttr::get(
            function.getContext(), sim::CaptureKind::Formal))}));
    evaluator.setArgAttrsAttr(builder.getArrayAttr(argumentAttrs));

    Block *body = entry.splitBlock(entry.begin());
    Block *canceled = new Block;
    evaluator.getBody().push_back(canceled);
    OpBuilder entryBuilder = OpBuilder::atBlockEnd(&entry);
    Value currentEpoch;
    if (useControlEpoch) {
      auto current = sim::SimAssertionKillEpochOp::create(
          entryBuilder, callbackLocation, stateType, entry.getArgument(0),
          assertionControlID);
      current->setAttr(killEpochAttr, builder.getUnitAttr());
      currentEpoch = current;
    } else {
      currentEpoch = sim::SimRefLoadOp::create(entryBuilder, callbackLocation,
                                               stateType, epochReference);
    }
    Value current = arith::CmpIOp::create(entryBuilder, callbackLocation,
                                          arith::CmpIPredicate::eq,
                                          currentEpoch, expectedEpoch);
    cf::CondBranchOp::create(entryBuilder, callbackLocation, current, body,
                             canceled);
    OpBuilder canceledBuilder = OpBuilder::atBlockEnd(canceled);
    sim::SimReturnOp::create(canceledBuilder, callbackLocation, ValueRange{});
    captures.push_back(epochStorage);
  };

  if (disableEpoch)
    appendEpochArguments(disableEpoch, /*useControlEpoch=*/false);
  if (killEpochStorage)
    appendEpochArguments(killEpochStorage, /*useControlEpoch=*/true);
}

SmallVector<Value>
ConcurrentAssertionLowering::materializeReactiveCallbackCaptures(
    ArrayRef<Value> callbackCaptures, Location callbackLocation) {
  SmallVector<Value> captures;
  for (Value capture : callbackCaptures) {
    captures.push_back(capture);
    if (capture == disableEpoch)
      captures.push_back(sim::SimRefLoadOp::create(builder, callbackLocation,
                                                   stateType, disableEpoch));
    if (capture == killEpochStorage)
      captures.push_back(sim::SimRefLoadOp::create(
          builder, callbackLocation, stateType, killEpochStorage));
  }
  return captures;
}

LogicalResult ConcurrentAssertionLowering::outlineDisableObserver(
    ArrayRef<Value> stateStorages) {
  if (!disable)
    return success();
  if (!disableDesign || !disableObserverBinding)
    return function.emitError(
               "concurrent disable outlining requires a design and "
               "observer"),
           failure();

  // IEEE 1800-2023 16.12: the disable condition aborts every attempt live
  // at any time between its Observed start and its end, inclusive; a
  // Reactive disable in the attempt's final time step still revokes its
  // queued report. Two detached actors watch each false-to-true transition:
  //  - an Active canceller clears live attempts before the next Observed
  //    evaluation, so an Active/NBA pulse cannot cancel attempts that only
  //    start after it ended;
  //  - a Reactive revoker advances the report epoch, but only for a
  //    transition the canceller has not yet serviced, i.e. one after the
  //    Observed region of this step. A pre-Observed pulse leaves the
  //    reports of attempts started after it intact.
  unsigned extraBegin = 1 + disableObserverBinding.getValues().size() + 1;
  Value canceller = makeDisableActor(
      disableDesign, disable, disableObserverBinding, initialDisable, "cancel",
      sim::EventRegion::Active, stateStorages,
      [&](OpBuilder &cancelBuilder, Block &entry) {
        Value cancelZero = arith::ConstantOp::create(
            cancelBuilder, getSemanticLocation(disable), stateType,
            cancelBuilder.getI64IntegerAttr(0));
        for (unsigned index = 0; index != stateStorages.size(); ++index)
          sim::SimRefStoreOp::create(cancelBuilder,
                                     getSemanticLocation(disable), cancelZero,
                                     entry.getArgument(extraBegin + index));
      });
  makeDisableActor(
      disableDesign, disable, disableObserverBinding, initialDisable, "revoke",
      sim::EventRegion::Reactive, ArrayRef<Value>{disableEpoch, canceller},
      [&](OpBuilder &revokeBuilder, Block &entry) {
        Location at = getSemanticLocation(disable);
        Value epochReference = entry.getArgument(extraBegin);
        Value pending = sim::SimProcessEventPendingOp::create(
            revokeBuilder, at, entry.getArgument(extraBegin + 1));
        Value epoch = sim::SimRefLoadOp::create(revokeBuilder, at, stateType,
                                                epochReference);
        Value step =
            arith::ExtUIOp::create(revokeBuilder, at, stateType, pending);
        sim::SimRefStoreOp::create(
            revokeBuilder, at,
            arith::AddIOp::create(revokeBuilder, at, epoch, step),
            epochReference);
      });
  return success();
}

LogicalResult ConcurrentAssertionLowering::cancelDisabledSample(
    Block *wait, ArrayRef<Value> stateStorages) {
  if (!disable)
    return success();
  FailureOr<Value> currentDisable = unit.lowerExpression(disable);
  if (failed(currentDisable))
    return failure();
  FailureOr<Value> disabled =
      unit.truthValue(*currentDisable, getSemanticLocation(disable));
  if (failed(disabled))
    return failure();
  Block *cancelSample = unit.addBlock();
  Block *evaluateSample = unit.addBlock();
  cf::CondBranchOp::create(builder, getSemanticLocation(disable), *disabled,
                           cancelSample, ValueRange{}, evaluateSample,
                           ValueRange{});
  unit.setCurrent(cancelSample);
  for (Value storage : stateStorages)
    sim::SimRefStoreOp::create(builder, getSemanticLocation(disable), zero,
                               storage);
  Value epoch = sim::SimRefLoadOp::create(builder, getSemanticLocation(disable),
                                          stateType, disableEpoch);
  Value one =
      arith::ConstantOp::create(builder, getSemanticLocation(disable),
                                stateType, builder.getI64IntegerAttr(1));
  Value nextEpoch =
      arith::AddIOp::create(builder, getSemanticLocation(disable), epoch, one);
  sim::SimRefStoreOp::create(builder, getSemanticLocation(disable), nextEpoch,
                             disableEpoch);
  cf::BranchOp::create(builder, getSemanticLocation(disable), wait);
  unit.setCurrent(evaluateSample);
  return success();
}

LogicalResult
ConcurrentAssertionLowering::cancelKilledSample(ArrayRef<Value> stateStorages,
                                                ArrayRef<Value> queues) {
  if (!killEpochStorage)
    return success();
  Value context = function.getBody().front().getArgument(0);
  auto currentEpoch = sim::SimAssertionKillEpochOp::create(
      builder, location, stateType, context, assertionControlID);
  sim::mark<sim::metadata::ConcurrentKillEpochCheck>(currentEpoch);
  Value seenEpoch =
      sim::SimRefLoadOp::create(builder, location, stateType, killEpochStorage);
  Value current = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::eq, currentEpoch, seenEpoch);
  Block *cancelLive = unit.addBlock();
  Block *continueSample = unit.addBlock();
  cf::CondBranchOp::create(builder, location, current, continueSample,
                           ValueRange{}, cancelLive, ValueRange{});
  unit.setCurrent(cancelLive);
  for (Value storage : stateStorages)
    if (storage)
      sim::SimRefStoreOp::create(builder, location, zero, storage);
  for (Value queue : queues)
    sim::SimContainerDeleteOp::create(builder, location, queue);
  sim::SimRefStoreOp::create(builder, location, currentEpoch, killEpochStorage);
  cf::BranchOp::create(builder, location, continueSample);
  unit.setCurrent(continueSample);
  return success();
}

void ConcurrentAssertionLowering::scheduleReportedResult(bool passed) {
  std::optional<ReportCallback> &report = passed ? passReport : failReport;
  if (!report)
    return;
  SmallVector<Value> captures =
      materializeReactiveCallbackCaptures(report->captures, report->location);
  sim::SimSpawnOp::create(builder, report->location,
                          report->function.getSymNameAttr(), captures,
                          ArrayAttr{}, ArrayAttr{});
}

void ConcurrentAssertionLowering::scheduleResult(bool passed) {
  scheduleReportedResult(temporalNegation ? !passed : passed);
}

bool ConcurrentAssertionLowering::shouldScheduleReportedResult(bool passed) {
  return (passed ? passReport : failReport).has_value();
}

bool ConcurrentAssertionLowering::shouldScheduleResult(bool operandPassed) {
  bool reportedPassed = temporalNegation ? !operandPassed : operandPassed;
  // A cover-property pass action executes for both vacuous and nonvacuous
  // successful attempts.  Query the actual outlined callback as well, so
  // silent pass/fail directions do not materialize empty conditional CFG.
  return shouldScheduleReportedResult(reportedPassed);
}

void ConcurrentAssertionLowering::scheduleCount(Value count, bool passed) {
  bool reportedPassed = temporalNegation ? !passed : passed;
  std::optional<ReportCallback> &report =
      reportedPassed ? passReport : failReport;
  if (!report)
    return;
  Value one = arith::ConstantOp::create(builder, location, stateType,
                                        builder.getI64IntegerAttr(1));
  Block *loop = unit.addBlock();
  Block *body = unit.addBlock();
  Block *done = unit.addBlock();
  loop->addArgument(stateType, location);
  cf::BranchOp::create(builder, location, loop, ValueRange{count});
  unit.setCurrent(loop);
  Value remaining = loop->getArgument(0);
  Value nonzero = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::ne, remaining, zero);
  cf::CondBranchOp::create(builder, location, nonzero, body, ValueRange{}, done,
                           ValueRange{});
  unit.setCurrent(body);
  scheduleResult(passed);
  Value next = arith::SubIOp::create(builder, location, remaining, one);
  cf::BranchOp::create(builder, location, loop, ValueRange{next});
  unit.setCurrent(done);
}

// Compute the number of new attempts entering an aggregate persistent
// consequent on this clock. A missing antecedent denotes a standalone
// property. Nonoverlapped composition shifts a true antecedent through one
// explicit handoff cell; a false antecedent completes at once.
Value ConcurrentAssertionLowering::computePersistentAttemptCount(
    Value attemptEnabled, Value antecedentTruth, Value handoffStorage) {
  if (!antecedentTruth)
    return countNewAttempt(attemptEnabled);

  Value activeAntecedent = gateNewAttempt(antecedentTruth, attemptEnabled);
  Value trueValue = arith::ConstantOp::create(
      builder, location, builder.getI1Type(), builder.getBoolAttr(true));
  Value antecedentFailed =
      arith::XOrIOp::create(builder, location, antecedentTruth, trueValue);
  Value activeAntecedentFailure =
      gateNewAttempt(antecedentFailed, attemptEnabled);
  Value one = arith::ConstantOp::create(builder, location, stateType,
                                        builder.getI64IntegerAttr(1));
  Value activation =
      arith::SelectOp::create(builder, location, activeAntecedent, one, zero);
  sim::mark<sim::metadata::PersistentImplicationActivation>(
      activation.getDefiningOp());
  Value antecedentResultCount = arith::SelectOp::create(
      builder, location, activeAntecedentFailure, one, zero);
  sim::mark<sim::metadata::PersistentImplicationAntecedentResult>(
      antecedentResultCount.getDefiningOp());
  scheduleCount(antecedentResultCount, !followedBy);

  if (!handoffStorage)
    return activation;
  Value handoffActivation =
      sim::SimRefLoadOp::create(builder, location, stateType, handoffStorage);
  sim::SimRefStoreOp::create(builder, location, activation, handoffStorage);
  return handoffActivation;
}

LogicalResult ConcurrentAssertionLowering::outlineCountedEndOfSimulation(
    ArrayRef<Value> countStorages, ArrayRef<Value> bitsetStorages, bool passed,
    StringRef identityTag, Operation *source) {
  if (temporalNegation)
    passed = !passed;
  std::optional<ReportCallback> &report = passed ? passReport : failReport;
  if ((countStorages.empty() && bitsetStorages.empty()) || !report)
    return success();

  auto design = function->getParentOfType<sim::SimDesignOp>();
  if (!design)
    return function.emitError("counted end-of-simulation completion requires a "
                              "simulation design"),
           failure();

  uint64_t scopeID = 0;
  std::string parentHierarchy = function.getSymName().str();
  uint64_t parentID = function.getCodeUnitId().value_or(0);
  for (sim::SimCodeUnitDeclOp declaration :
       design.getBody().front().getOps<sim::SimCodeUnitDeclOp>()) {
    if (declaration.getId() != parentID)
      continue;
    scopeID = declaration.getScopeId();
    parentHierarchy = declaration.getHierarchicalName().str();
    break;
  }

  Value context = function.getBody().front().getArgument(0);
  SmallVector<Value> captures{context};
  DenseMap<Value, unsigned> captureIndices;
  captureIndices.try_emplace(context, 0);
  SmallVector<unsigned> countIndices;
  for (Value storage : countStorages) {
    auto [entry, inserted] =
        captureIndices.try_emplace(storage, captures.size());
    if (inserted)
      captures.push_back(storage);
    countIndices.push_back(entry->second);
  }
  SmallVector<unsigned> bitsetIndices;
  for (Value storage : bitsetStorages) {
    auto [entry, inserted] =
        captureIndices.try_emplace(storage, captures.size());
    if (inserted)
      captures.push_back(storage);
    bitsetIndices.push_back(entry->second);
  }
  SmallVector<unsigned> reportCaptureIndices;
  for (Value capture : report->captures) {
    auto [entry, inserted] =
        captureIndices.try_emplace(capture, captures.size());
    if (inserted)
      captures.push_back(capture);
    reportCaptureIndices.push_back(entry->second);
  }
  SmallVector<Type> inputTypes;
  SmallVector<DictionaryAttr> argumentAttrs;
  for (auto [index, capture] : llvm::enumerate(captures)) {
    inputTypes.push_back(capture.getType());
    SmallVector<NamedAttribute> metadata;
    if (auto argument = dyn_cast<BlockArgument>(capture);
        argument && argument.getOwner() == &function.getBody().front()) {
      if (DictionaryAttr sourceAttrs =
              function.getArgAttrDict(argument.getArgNumber()))
        llvm::append_range(metadata, sourceAttrs);
    }
    if (metadata.empty())
      metadata.push_back(
          sim::named<sim::metadata::CaptureKind>(sim::CaptureKindAttr::get(
              function.getContext(), index == 0 ? sim::CaptureKind::Context
                                                : sim::CaptureKind::Formal)));
    if (isa<sim::RefType>(capture.getType()) &&
        !isStaticallyAllocatedOverrideTarget(capture))
      metadata.push_back(sim::named<sim::metadata::AutomaticReferenceCapture>(
          builder.getUnitAttr()));
    argumentAttrs.push_back(builder.getDictionaryAttr(metadata));
  }

  std::string symbol = (function.getSymName() + ".$concurrent_eos_count." +
                        Twine(node) + "." + identityTag)
                           .str();
  std::string identity =
      (function.getSymName() + ".$concurrent_eos_count_identity." +
       Twine(node) + "." + identityTag)
          .str();
  uint64_t codeUnitID = stableCodeUnitID(identity);
  std::string hierarchy = (Twine(parentHierarchy) + ".$concurrent_eos_count." +
                           Twine(node) + "." + identityTag)
                              .str();
  OpBuilder outlineBuilder(function);
  outlineBuilder.setInsertionPoint(function);
  sim::SimCodeUnitDeclOp::create(
      outlineBuilder, getSemanticLocation(source), codeUnitID, scopeID,
      sim::EntryKind::Final, outlineBuilder.getStringAttr(hierarchy),
      outlineBuilder.getStringAttr(
          "counted concurrent assertion end-of-simulation coordinator"),
      outlineBuilder.getUnitAttr());
  SmallVector<NamedAttribute> attributes{
      sim::named<sim::metadata::Bindings>(outlineBuilder.getArrayAttr({})),
      outlineBuilder.getNamedAttr("code_unit_id",
                                  outlineBuilder.getI64IntegerAttr(codeUnitID)),
      outlineBuilder.getNamedAttr("internal", outlineBuilder.getUnitAttr()),
      outlineBuilder.getNamedAttr(
          "home_region", sim::EventRegionAttr::get(function.getContext(),
                                                   sim::EventRegion::Active)),
      outlineBuilder.getNamedAttr(
          "domain", sim::ExecutionDomainAttr::get(
                        function.getContext(), sim::ExecutionDomain::Design)),
      sim::named<sim::metadata::HierarchicalName>(
          outlineBuilder.getStringAttr(hierarchy)),
  };
  sim::SimFuncOp coordinator = sim::SimFuncOp::create(
      outlineBuilder, getSemanticLocation(source), symbol,
      FunctionType::get(function.getContext(), inputTypes, TypeRange{}),
      sim::EntryKind::Final, attributes, argumentAttrs);
  SymbolTable::setSymbolVisibility(coordinator,
                                   SymbolTable::Visibility::Private);
  ::talos::schedule::set<::talos::schedule::Field::ConcurrentEosCoordinator>(
      coordinator, builder.getUnitAttr());
  ::talos::schedule::set<::talos::schedule::Field::ConcurrentEosCounted>(
      coordinator, builder.getUnitAttr());
  ::talos::schedule::set<::talos::schedule::Field::DetachedControls>(
      coordinator, builder.getUnitAttr());
  if (identityTag.starts_with("multiclock_"))
    sim::mark<sim::metadata::MulticlockSequenceEosCoordinator>(coordinator);

  Block &entry = coordinator.getBody().front();
  OpBuilder entryBuilder = OpBuilder::atBlockEnd(&entry);
  Value count =
      arith::ConstantOp::create(entryBuilder, getSemanticLocation(source),
                                stateType, entryBuilder.getI64IntegerAttr(0));
  for (unsigned index : countIndices) {
    Value amount =
        sim::SimRefLoadOp::create(entryBuilder, getSemanticLocation(source),
                                  stateType, entry.getArgument(index));
    count = arith::AddIOp::create(entryBuilder, getSemanticLocation(source),
                                  count, amount);
  }
  Value one =
      arith::ConstantOp::create(entryBuilder, getSemanticLocation(source),
                                stateType, entryBuilder.getI64IntegerAttr(1));
  Block *current = &entry;
  for (unsigned index : bitsetIndices) {
    OpBuilder currentBuilder = OpBuilder::atBlockEnd(current);
    Value bits =
        sim::SimRefLoadOp::create(currentBuilder, getSemanticLocation(source),
                                  stateType, entry.getArgument(index));
    Block *bitLoop = new Block;
    Block *bitBody = new Block;
    Block *bitDone = new Block;
    bitLoop->addArgument(stateType, getSemanticLocation(source));
    bitLoop->addArgument(stateType, getSemanticLocation(source));
    bitDone->addArgument(stateType, getSemanticLocation(source));
    coordinator.getBody().push_back(bitLoop);
    coordinator.getBody().push_back(bitBody);
    coordinator.getBody().push_back(bitDone);
    cf::BranchOp::create(currentBuilder, getSemanticLocation(source), bitLoop,
                         ValueRange{bits, count});

    OpBuilder bitLoopBuilder = OpBuilder::atBlockEnd(bitLoop);
    Value remainingBits = bitLoop->getArgument(0);
    Value accumulated = bitLoop->getArgument(1);
    Value hasBits = arith::CmpIOp::create(
        bitLoopBuilder, getSemanticLocation(source), arith::CmpIPredicate::ne,
        remainingBits,
        arith::ConstantOp::create(bitLoopBuilder, getSemanticLocation(source),
                                  stateType,
                                  bitLoopBuilder.getI64IntegerAttr(0)));
    cf::CondBranchOp::create(bitLoopBuilder, getSemanticLocation(source),
                             hasBits, bitBody, ValueRange{}, bitDone,
                             ValueRange{accumulated});

    OpBuilder bitBodyBuilder = OpBuilder::atBlockEnd(bitBody);
    Value decremented = arith::SubIOp::create(
        bitBodyBuilder, getSemanticLocation(source), remainingBits, one);
    Value nextBits =
        arith::AndIOp::create(bitBodyBuilder, getSemanticLocation(source),
                              remainingBits, decremented);
    Value nextAccumulated = arith::AddIOp::create(
        bitBodyBuilder, getSemanticLocation(source), accumulated, one);
    cf::BranchOp::create(bitBodyBuilder, getSemanticLocation(source), bitLoop,
                         ValueRange{nextBits, nextAccumulated});
    current = bitDone;
    count = bitDone->getArgument(0);
  }
  Block *loop = new Block;
  Block *body = new Block;
  Block *done = new Block;
  loop->addArgument(stateType, getSemanticLocation(source));
  coordinator.getBody().push_back(loop);
  coordinator.getBody().push_back(body);
  coordinator.getBody().push_back(done);
  OpBuilder currentBuilder = OpBuilder::atBlockEnd(current);
  cf::BranchOp::create(currentBuilder, getSemanticLocation(source), loop,
                       ValueRange{count});

  OpBuilder loopBuilder = OpBuilder::atBlockEnd(loop);
  Value remaining = loop->getArgument(0);
  Value nonzero = arith::CmpIOp::create(
      loopBuilder, getSemanticLocation(source), arith::CmpIPredicate::ne,
      remaining,
      arith::ConstantOp::create(loopBuilder, getSemanticLocation(source),
                                stateType, loopBuilder.getI64IntegerAttr(0)));
  cf::CondBranchOp::create(loopBuilder, getSemanticLocation(source), nonzero,
                           body, ValueRange{}, done, ValueRange{});

  OpBuilder bodyBuilder = OpBuilder::atBlockEnd(body);
  SmallVector<Value> reportOperands;
  for (auto [capture, index] :
       llvm::zip_equal(report->captures, reportCaptureIndices)) {
    Value argument = entry.getArgument(index);
    reportOperands.push_back(argument);
    if (capture == disableEpoch || capture == killEpochStorage)
      reportOperands.push_back(sim::SimRefLoadOp::create(
          bodyBuilder, report->location, stateType, argument));
  }
  sim::SimSpawnOp::create(bodyBuilder, report->location,
                          report->function.getSymNameAttr(), reportOperands,
                          ArrayAttr{}, ArrayAttr{});
  Value next = arith::SubIOp::create(bodyBuilder, getSemanticLocation(source),
                                     remaining, one);
  cf::BranchOp::create(bodyBuilder, getSemanticLocation(source), loop,
                       ValueRange{next});

  OpBuilder doneBuilder = OpBuilder::atBlockEnd(done);
  sim::SimReturnOp::create(doneBuilder, getSemanticLocation(source),
                           ValueRange{});
  sim::SimSpawnOp::create(builder, getSemanticLocation(source),
                          coordinator.getSymNameAttr(), captures, ArrayAttr{},
                          ArrayAttr{});
  return success();
}

FailureOr<std::optional<ConcurrentAssertionLowering::PersistentAbortPlan>>
ConcurrentAssertionLowering::preparePersistentAbort(
    ArrayRef<Value> countStorages, ArrayRef<Value> bitsetStorages) {
  if (!abort)
    return std::optional<PersistentAbortPlan>{};
  if (countStorages.empty() && bitsetStorages.empty())
    return function.emitError(
               "persistent property abort requires aggregate monitor state"),
           failure();

  auto design = function->getParentOfType<sim::SimDesignOp>();
  if (!design)
    return function.emitError(
               "persistent property abort requires a simulation design"),
           failure();

  bool accepted = abort.getAction() == semantic::SVAssertionAbortAction::Accept;
  bool reportedPassed = temporalNegationOutsideAbort ? !accepted : accepted;
  std::optional<ReportCallback> *selectedReport =
      reportedPassed ? &passReport : &failReport;
  bool emitReports = selectedReport->has_value();

  Value context = function.getBody().front().getArgument(0);
  SmallVector<Value> captures{context};
  DenseMap<Value, unsigned> captureIndices;
  captureIndices.try_emplace(context, 0);
  auto appendCapture = [&](Value value) {
    auto [entry, inserted] = captureIndices.try_emplace(value, captures.size());
    if (inserted)
      captures.push_back(value);
    return entry->second;
  };
  SmallVector<unsigned> countIndices;
  for (Value storage : countStorages)
    countIndices.push_back(appendCapture(storage));
  SmallVector<unsigned> bitsetIndices;
  for (Value storage : bitsetStorages)
    bitsetIndices.push_back(appendCapture(storage));
  SmallVector<unsigned> reportCaptureIndices;
  if (emitReports)
    for (Value capture : (*selectedReport)->captures)
      reportCaptureIndices.push_back(appendCapture(capture));
  SmallVector<Type> inputTypes;
  SmallVector<DictionaryAttr> argumentAttrs;
  for (auto [index, capture] : llvm::enumerate(captures)) {
    inputTypes.push_back(capture.getType());
    SmallVector<NamedAttribute> metadata;
    if (auto argument = dyn_cast<BlockArgument>(capture);
        argument && argument.getOwner() == &function.getBody().front()) {
      if (DictionaryAttr sourceAttrs =
              function.getArgAttrDict(argument.getArgNumber()))
        llvm::append_range(metadata, sourceAttrs);
    }
    if (metadata.empty())
      metadata.push_back(
          sim::named<sim::metadata::CaptureKind>(sim::CaptureKindAttr::get(
              function.getContext(), index == 0 ? sim::CaptureKind::Context
                                                : sim::CaptureKind::Formal)));
    if (isa<sim::RefType>(capture.getType()) &&
        !isStaticallyAllocatedOverrideTarget(capture))
      metadata.push_back(sim::named<sim::metadata::AutomaticReferenceCapture>(
          builder.getUnitAttr()));
    argumentAttrs.push_back(builder.getDictionaryAttr(metadata));
  }
  unsigned extraCountIndex = inputTypes.size();
  inputTypes.push_back(stateType);
  argumentAttrs.push_back(builder.getDictionaryAttr(
      {sim::named<sim::metadata::CaptureKind>(sim::CaptureKindAttr::get(
          function.getContext(), sim::CaptureKind::Formal))}));

  uint64_t scopeID = 0;
  std::string parentHierarchy = function.getSymName().str();
  uint64_t parentID = function.getCodeUnitId().value_or(0);
  for (sim::SimCodeUnitDeclOp declaration :
       design.getBody().front().getOps<sim::SimCodeUnitDeclOp>()) {
    if (declaration.getId() != parentID)
      continue;
    scopeID = declaration.getScopeId();
    parentHierarchy = declaration.getHierarchicalName().str();
    break;
  }

  StringRef action = accepted ? "accept" : "reject";
  std::string symbol = (function.getSymName() + ".$concurrent_abort_count." +
                        Twine(node) + "." + action)
                           .str();
  std::string identity =
      (function.getSymName() + ".$concurrent_abort_count_identity." +
       Twine(node) + "." + action)
          .str();
  uint64_t codeUnitID = stableCodeUnitID(identity);
  std::string hierarchy =
      (Twine(parentHierarchy) + ".$concurrent_abort_count." + Twine(node) +
       "." + action)
          .str();
  OpBuilder outlineBuilder(function);
  outlineBuilder.setInsertionPoint(function);
  sim::SimCodeUnitDeclOp::create(
      outlineBuilder, getSemanticLocation(abort), codeUnitID, scopeID,
      sim::EntryKind::Function, outlineBuilder.getStringAttr(hierarchy),
      outlineBuilder.getStringAttr(
          "counted persistent concurrent assertion abort dispatcher"),
      outlineBuilder.getUnitAttr());
  SmallVector<NamedAttribute> attributes{
      sim::named<sim::metadata::Bindings>(outlineBuilder.getArrayAttr({})),
      outlineBuilder.getNamedAttr("code_unit_id",
                                  outlineBuilder.getI64IntegerAttr(codeUnitID)),
      outlineBuilder.getNamedAttr("internal", outlineBuilder.getUnitAttr()),
      outlineBuilder.getNamedAttr(
          "home_region", sim::EventRegionAttr::get(function.getContext(),
                                                   sim::EventRegion::Active)),
      outlineBuilder.getNamedAttr(
          "domain", sim::ExecutionDomainAttr::get(
                        function.getContext(), sim::ExecutionDomain::Design)),
      sim::named<sim::metadata::HierarchicalName>(
          outlineBuilder.getStringAttr(hierarchy)),
  };
  sim::SimFuncOp dispatcher = sim::SimFuncOp::create(
      outlineBuilder, getSemanticLocation(abort), symbol,
      FunctionType::get(function.getContext(), inputTypes, TypeRange{}),
      sim::EntryKind::Function, attributes, argumentAttrs);
  SymbolTable::setSymbolVisibility(dispatcher,
                                   SymbolTable::Visibility::Private);
  sim::mark<sim::metadata::ConcurrentAbortCounted>(dispatcher);

  Block &entry = dispatcher.getBody().front();
  OpBuilder entryBuilder = OpBuilder::atBlockEnd(&entry);
  Value dispatchZero =
      arith::ConstantOp::create(entryBuilder, getSemanticLocation(abort),
                                stateType, entryBuilder.getI64IntegerAttr(0));
  Value total = entry.getArgument(extraCountIndex);
  for (unsigned index : countIndices) {
    Value amount =
        sim::SimRefLoadOp::create(entryBuilder, getSemanticLocation(abort),
                                  stateType, entry.getArgument(index));
    total = arith::AddIOp::create(entryBuilder, getSemanticLocation(abort),
                                  total, amount);
    sim::SimRefStoreOp::create(entryBuilder, getSemanticLocation(abort),
                               dispatchZero, entry.getArgument(index));
  }

  // Count every live attempt represented by a bitset without introducing a
  // Math dialect dependency into design bytecode. Kernighan's recurrence
  // clears the least-significant set bit on each trip, so the generated CFG
  // is proportional to the number of live attempts rather than the fixed
  // state width. Each completed loop carries the accumulated total into the
  // next bitset.
  Value one;
  if (!bitsetIndices.empty() || emitReports)
    one =
        arith::ConstantOp::create(entryBuilder, getSemanticLocation(abort),
                                  stateType, entryBuilder.getI64IntegerAttr(1));
  Block *currentBlock = &entry;
  for (unsigned index : bitsetIndices) {
    OpBuilder currentBuilder = OpBuilder::atBlockEnd(currentBlock);
    Value bits =
        sim::SimRefLoadOp::create(currentBuilder, getSemanticLocation(abort),
                                  stateType, entry.getArgument(index));
    sim::SimRefStoreOp::create(currentBuilder, getSemanticLocation(abort),
                               dispatchZero, entry.getArgument(index));

    Block *bitLoop = new Block;
    Block *bitBody = new Block;
    Block *bitDone = new Block;
    bitLoop->addArgument(stateType, getSemanticLocation(abort));
    bitLoop->addArgument(stateType, getSemanticLocation(abort));
    bitDone->addArgument(stateType, getSemanticLocation(abort));
    dispatcher.getBody().push_back(bitLoop);
    dispatcher.getBody().push_back(bitBody);
    dispatcher.getBody().push_back(bitDone);
    cf::BranchOp::create(currentBuilder, getSemanticLocation(abort), bitLoop,
                         ValueRange{bits, total});

    OpBuilder loopBuilder = OpBuilder::atBlockEnd(bitLoop);
    Value remainingBits = bitLoop->getArgument(0);
    Value accumulated = bitLoop->getArgument(1);
    Value nonzero = arith::CmpIOp::create(
        loopBuilder, getSemanticLocation(abort), arith::CmpIPredicate::ne,
        remainingBits, dispatchZero);
    cf::CondBranchOp::create(loopBuilder, getSemanticLocation(abort), nonzero,
                             bitBody, ValueRange{}, bitDone,
                             ValueRange{accumulated});

    OpBuilder bodyBuilder = OpBuilder::atBlockEnd(bitBody);
    Value decremented = arith::SubIOp::create(
        bodyBuilder, getSemanticLocation(abort), remainingBits, one);
    Value nextBits = arith::AndIOp::create(
        bodyBuilder, getSemanticLocation(abort), remainingBits, decremented);
    Value nextAccumulated = arith::AddIOp::create(
        bodyBuilder, getSemanticLocation(abort), accumulated, one);
    cf::BranchOp::create(bodyBuilder, getSemanticLocation(abort), bitLoop,
                         ValueRange{nextBits, nextAccumulated});

    currentBlock = bitDone;
    total = bitDone->getArgument(0);
  }

  if (emitReports) {
    OpBuilder currentBuilder = OpBuilder::atBlockEnd(currentBlock);
    Block *loop = new Block;
    Block *body = new Block;
    Block *done = new Block;
    loop->addArgument(stateType, getSemanticLocation(abort));
    dispatcher.getBody().push_back(loop);
    dispatcher.getBody().push_back(body);
    dispatcher.getBody().push_back(done);
    cf::BranchOp::create(currentBuilder, getSemanticLocation(abort), loop,
                         ValueRange{total});

    OpBuilder loopBuilder = OpBuilder::atBlockEnd(loop);
    Value remaining = loop->getArgument(0);
    Value nonzero = arith::CmpIOp::create(
        loopBuilder, getSemanticLocation(abort), arith::CmpIPredicate::ne,
        remaining, dispatchZero);
    cf::CondBranchOp::create(loopBuilder, getSemanticLocation(abort), nonzero,
                             body, ValueRange{}, done, ValueRange{});

    OpBuilder bodyBuilder = OpBuilder::atBlockEnd(body);
    SmallVector<Value> reportOperands;
    for (auto [capture, index] :
         llvm::zip_equal((*selectedReport)->captures, reportCaptureIndices)) {
      Value argument = entry.getArgument(index);
      reportOperands.push_back(argument);
      if (capture == disableEpoch || capture == killEpochStorage)
        reportOperands.push_back(sim::SimRefLoadOp::create(
            bodyBuilder, (*selectedReport)->location, stateType, argument));
    }
    sim::SimSpawnOp::create(bodyBuilder, (*selectedReport)->location,
                            (*selectedReport)->function.getSymNameAttr(),
                            reportOperands, ArrayAttr{}, ArrayAttr{});
    Value next = arith::SubIOp::create(bodyBuilder, getSemanticLocation(abort),
                                       remaining, one);
    cf::BranchOp::create(bodyBuilder, getSemanticLocation(abort), loop,
                         ValueRange{next});

    OpBuilder doneBuilder = OpBuilder::atBlockEnd(done);
    sim::SimReturnOp::create(doneBuilder, getSemanticLocation(abort),
                             ValueRange{});
  } else {
    OpBuilder currentBuilder = OpBuilder::atBlockEnd(currentBlock);
    sim::SimReturnOp::create(currentBuilder, getSemanticLocation(abort),
                             ValueRange{});
  }

  PersistentAbortPlan plan{
      FlatSymbolRefAttr::get(function.getContext(), dispatcher.getSymName()),
      captures};
  if (abort.getIsSynchronous())
    return std::optional<PersistentAbortPlan>{std::move(plan)};

  // IEEE 1800-2017 16.12.14 evaluates an asynchronous abort condition from
  // sampled values at every simulation time step. The private runtime event
  // is published immediately after the Preponed plane is captured. Static
  // signal dependencies are deliberately omitted: their raw changes cannot
  // change the sampled condition until the next event and would only cause
  // redundant evaluator work later in the same slot.
  Value preponedEvent = createPreponedSnapshotEvent(
      builder, getSemanticLocation(abortCondition), context);
  FailureOr<Value> observer =
      unit.bindObserver(abortCondition, preponedEvent,
                        /*includeStaticDependencies=*/false);
  if (failed(observer))
    return emitError(getSemanticLocation(abortCondition))
               << "asynchronous property abort expression has no observer; "
                  "its operands are not executable",
           failure();
  auto observerBinding = observer->getDefiningOp<sim::SimObserverBindOp>();
  if (!observerBinding)
    return emitError(getSemanticLocation(abortCondition))
               << "asynchronous property abort expression has no observer "
                  "binding",
           failure();
  for (Value capture : observerBinding.getValues())
    if (isa<sim::RefType>(capture.getType()) &&
        !isStaticallyAllocatedOverrideTarget(capture))
      return emitError(getSemanticLocation(abortCondition))
                 << "asynchronous property abort cannot observe an "
                    "automatic variable",
             failure();
  appendObserverRequest(function, concurrentAbortObserverRequestAttrName,
                        observerBinding.getEvaluatorAttr());

  SmallVector<Value> actorCaptures{context};
  DenseMap<Value, unsigned> actorCaptureIndices;
  actorCaptureIndices.try_emplace(context, 0);
  auto appendActorCapture = [&](Value value) {
    auto [entry, inserted] =
        actorCaptureIndices.try_emplace(value, actorCaptures.size());
    if (inserted)
      actorCaptures.push_back(value);
    return entry->second;
  };
  SmallVector<unsigned> observerIndices;
  for (Value capture : observerBinding.getValues())
    observerIndices.push_back(appendActorCapture(capture));
  SmallVector<unsigned> dispatcherIndices;
  for (Value operand : plan.operands)
    dispatcherIndices.push_back(appendActorCapture(operand));

  SmallVector<Type> actorInputs;
  SmallVector<DictionaryAttr> actorArgumentAttrs;
  for (auto [index, capture] : llvm::enumerate(actorCaptures)) {
    actorInputs.push_back(capture.getType());
    SmallVector<NamedAttribute> metadata;
    if (auto argument = dyn_cast<BlockArgument>(capture);
        argument && argument.getOwner() == &function.getBody().front()) {
      if (DictionaryAttr sourceAttrs =
              function.getArgAttrDict(argument.getArgNumber()))
        llvm::append_range(metadata, sourceAttrs);
    }
    if (metadata.empty())
      metadata.push_back(
          sim::named<sim::metadata::CaptureKind>(sim::CaptureKindAttr::get(
              function.getContext(), index == 0 ? sim::CaptureKind::Context
                                                : sim::CaptureKind::Formal)));
    if (isa<sim::RefType>(capture.getType()) &&
        !isStaticallyAllocatedOverrideTarget(capture))
      metadata.push_back(sim::named<sim::metadata::AutomaticReferenceCapture>(
          builder.getUnitAttr()));
    actorArgumentAttrs.push_back(builder.getDictionaryAttr(metadata));
  }

  std::string actorSymbol =
      (function.getSymName() + ".$concurrent_abort." + Twine(node)).str();
  std::string actorIdentity =
      (function.getSymName() + ".$concurrent_abort_observer." + Twine(node))
          .str();
  uint64_t actorCodeUnitID = stableCodeUnitID(actorIdentity);
  std::string actorHierarchy =
      (Twine(parentHierarchy) + ".$concurrent_abort." + Twine(node)).str();
  sim::SimCodeUnitDeclOp::create(
      outlineBuilder, getSemanticLocation(abort), actorCodeUnitID, scopeID,
      sim::EntryKind::Fork, outlineBuilder.getStringAttr(actorHierarchy),
      outlineBuilder.getStringAttr("concurrent assertion abort observer"),
      outlineBuilder.getUnitAttr());
  SmallVector<NamedAttribute> actorAttributes{
      sim::named<sim::metadata::Bindings>(outlineBuilder.getArrayAttr({})),
      outlineBuilder.getNamedAttr(
          "code_unit_id", outlineBuilder.getI64IntegerAttr(actorCodeUnitID)),
      outlineBuilder.getNamedAttr("internal", outlineBuilder.getUnitAttr()),
      outlineBuilder.getNamedAttr(
          "home_region", sim::EventRegionAttr::get(function.getContext(),
                                                   sim::EventRegion::Reactive)),
      outlineBuilder.getNamedAttr(
          "domain", sim::ExecutionDomainAttr::get(
                        function.getContext(), sim::ExecutionDomain::Design)),
      sim::named<sim::metadata::HierarchicalName>(
          outlineBuilder.getStringAttr(actorHierarchy)),
  };
  sim::SimFuncOp actor = sim::SimFuncOp::create(
      outlineBuilder, getSemanticLocation(abort), actorSymbol,
      FunctionType::get(function.getContext(), actorInputs, TypeRange{}),
      sim::EntryKind::Fork, actorAttributes, actorArgumentAttrs);
  SymbolTable::setSymbolVisibility(actor, SymbolTable::Visibility::Private);
  ::talos::schedule::set<::talos::schedule::Field::ConcurrentAbort>(
      actor, builder.getUnitAttr());
  sim::mark<sim::metadata::ConcurrentAbortCounted>(actor);
  ::talos::schedule::set<::talos::schedule::Field::DetachedControls>(
      actor, builder.getUnitAttr());
  ::talos::schedule::set<::talos::schedule::Field::PrioritySignalResume>(
      actor, builder.getUnitAttr());

  Block &actorEntry = actor.getBody().front();
  Block *waitAbort = new Block;
  Block *abortLiveAttempts = new Block;
  actor.getBody().push_back(waitAbort);
  actor.getBody().push_back(abortLiveAttempts);
  OpBuilder actorEntryBuilder = OpBuilder::atBlockEnd(&actorEntry);
  cf::BranchOp::create(actorEntryBuilder, getSemanticLocation(abort),
                       waitAbort);

  OpBuilder waitBuilder = OpBuilder::atBlockEnd(waitAbort);
  SmallVector<Value> reboundValues;
  for (unsigned index : observerIndices)
    reboundValues.push_back(actorEntry.getArgument(index));
  auto reboundObserver = sim::SimObserverBindOp::create(
      waitBuilder, getSemanticLocation(abortCondition),
      observerBinding.getResult().getType(), observerBinding.getEvaluatorAttr(),
      reboundValues, observerBinding.getCaptureCountAttr());
  Value initialFalse = arith::ConstantOp::create(
      waitBuilder, getSemanticLocation(abortCondition), waitBuilder.getI1Type(),
      waitBuilder.getBoolAttr(false));
  SmallVector<Value> observed{reboundObserver.getResult(), initialFalse};
  auto abortWait = sim::SimSuspendObserveOp::create(
      waitBuilder, getSemanticLocation(abortCondition), observed, 0,
      ArrayRef<int32_t>{static_cast<int32_t>(sim::EdgeKind::Posedge)},
      ArrayRef<int32_t>{-1}, schedule::ContinuationSiteAttr{},
      sim::EventRegionAttr::get(function.getContext(),
                                sim::EventRegion::Reactive),
      abortLiveAttempts);
  ::talos::schedule::set<::talos::schedule::Field::ConcurrentAbortLevelTrue>(
      abortWait, builder.getUnitAttr());

  OpBuilder abortBuilder = OpBuilder::atBlockEnd(abortLiveAttempts);
  SmallVector<Value> dispatcherOperands;
  for (unsigned index : dispatcherIndices)
    dispatcherOperands.push_back(actorEntry.getArgument(index));
  dispatcherOperands.push_back(
      arith::ConstantOp::create(abortBuilder, getSemanticLocation(abort),
                                stateType, abortBuilder.getI64IntegerAttr(0)));
  sim::SimCallOp::create(abortBuilder, getSemanticLocation(abort), TypeRange{},
                         plan.dispatcher, dispatcherOperands, ArrayAttr{},
                         ArrayAttr{});
  cf::BranchOp::create(abortBuilder, getSemanticLocation(abort), waitAbort);

  sim::SimSpawnOp::create(builder, getSemanticLocation(abort),
                          actor.getSymNameAttr(), actorCaptures, ArrayAttr{},
                          ArrayAttr{});
  return std::optional<PersistentAbortPlan>{std::move(plan)};
}

LogicalResult ConcurrentAssertionLowering::abortPersistentSample(
    Block *wait, const std::optional<PersistentAbortPlan> &plan,
    Value currentAttemptCount) {
  if (!plan)
    return success();
  // Both synchronous and asynchronous abort conditions use the current
  // clock occurrence's Preponed sample. The asynchronous observer covers
  // every intervening time slot through the private snapshot event.
  FailureOr<Value> condition = unit.lowerExpression(abortCondition);
  if (failed(condition))
    return failure();
  FailureOr<Value> aborts =
      unit.truthValue(*condition, getSemanticLocation(abortCondition));
  if (failed(aborts))
    return failure();

  Block *aborted = unit.addBlock();
  Block *evaluate = unit.addBlock();
  cf::CondBranchOp::create(builder, getSemanticLocation(abort), *aborts,
                           aborted, ValueRange{}, evaluate, ValueRange{});
  unit.setCurrent(aborted);
  SmallVector<Value> dispatcherOperands(plan->operands);
  dispatcherOperands.push_back(currentAttemptCount);
  sim::SimCallOp::create(builder, getSemanticLocation(abort), TypeRange{},
                         plan->dispatcher, dispatcherOperands, ArrayAttr{},
                         ArrayAttr{});
  cf::BranchOp::create(builder, getSemanticLocation(abort), wait);
  unit.setCurrent(evaluate);
  return success();
}

LogicalResult ConcurrentAssertionLowering::outlineEndOfSimulationReports(
    ArrayRef<Value> liveStateStorages, size_t horizon, size_t firstLiveAge,
    std::optional<bool> operandStrongOverride,
    std::optional<bool> completionPassedOverride, StringRef identitySuffix,
    ArrayRef<Value> actionStateStorages, Value pendingCount) {
  if (!endStrengthSource)
    return success();
  bool operandStrong = operandStrongOverride.value_or(
      endStrength
          ? endStrength.getStrength() == semantic::SVAssertionStrength::Strong
          // A sequence is weak by default only as the property of
          // assert/assume. Cover-property and restrict use strong
          // sequence semantics.
          : !assertion);
  bool outerStrong = temporalNegation ? !operandStrong : operandStrong;
  semantic::SVAssertionStrength outerStrength =
      outerStrong ? semantic::SVAssertionStrength::Strong
                  : semantic::SVAssertionStrength::Weak;
  if (!completionPassedOverride) {
    sim::mark<sim::metadata::StrongWeakMonitor>(function);
    sim::set<sim::metadata::EndOfSimulationStrength>(
        function, builder.getStringAttr(
                      semantic::stringifySVAssertionStrength(outerStrength)));
    if (temporalNegation)
      sim::set<sim::metadata::NegatedOperandEndOfSimulationStrength>(
          function,
          builder.getStringAttr(semantic::stringifySVAssertionStrength(
              operandStrong ? semantic::SVAssertionStrength::Strong
                            : semantic::SVAssertionStrength::Weak)));
  }

  // A one-cycle property has no incomplete attempt at end of simulation.
  // For longer traces each age bit denotes one distinct property attempt.
  // Branching alternatives may carry the same attempt in several state
  // words, so the final coordinator first unions those words and then emits
  // exactly one completion per live age, oldest-first.
  //
  // A successful cover-property attempt executes its pass action regardless
  // of whether separate operator-specific vacuity accounting classifies it
  // as vacuous. In particular, IEEE 16.14.8 classifies sequence properties
  // and explicit strong/weak sequence properties as nonvacuous.
  bool operandPassed = !operandStrong;
  bool completionPassed = completionPassedOverride.value_or(operandPassed);
  if (temporalNegation)
    completionPassed = !completionPassed;
  Value actionStateStorage;
  if (!actionStateStorages.empty()) {
    if (actionStateStorages.size() != 3)
      return function.emitError(
                 "captured assertion action state requires three class "
                 "bitsets"),
             failure();
    unsigned actionClass =
        completionPassed ? (completionPassedOverride ? 1u : 0u) : 2u;
    actionStateStorage = actionStateStorages[actionClass];
  }
  std::optional<ReportCallback> *selectedReport =
      completionPassed ? &passReport : &failReport;
  if ((pendingCount ||
       (horizon > firstLiveAge && !liveStateStorages.empty())) &&
      *selectedReport) {
    auto design = function->getParentOfType<sim::SimDesignOp>();
    if (!design)
      return function.emitError(
                 "strong/weak finalization requires a simulation design"),
             failure();

    uint64_t scopeID = 0;
    std::string parentHierarchy = function.getSymName().str();
    uint64_t parentID = function.getCodeUnitId().value_or(0);
    for (sim::SimCodeUnitDeclOp declaration :
         design.getBody().front().getOps<sim::SimCodeUnitDeclOp>()) {
      if (declaration.getId() != parentID)
        continue;
      scopeID = declaration.getScopeId();
      parentHierarchy = declaration.getHierarchicalName().str();
      break;
    }

    ReportCallback &report = **selectedReport;
    StringRef spelling =
        completionPassedOverride
            ? (completionPassed ? "pass" : "fail")
            : semantic::stringifySVAssertionStrength(outerStrength);
    std::string suffix = identitySuffix.empty()
                             ? std::string{}
                             : (Twine(".") + identitySuffix).str();
    std::string reportSymbol =
        (function.getSymName() + ".$concurrent_eos_report." + Twine(node) +
         "." + spelling + suffix)
            .str();
    std::string reportIdentity =
        (function.getSymName() + ".$concurrent_eos_report_identity." +
         Twine(node) + "." + spelling + suffix)
            .str();
    uint64_t reportCodeUnitID = stableCodeUnitID(reportIdentity);
    std::string reportHierarchy =
        (Twine(parentHierarchy) + ".$concurrent_eos_report." + Twine(node) +
         "." + spelling + suffix)
            .str();

    OpBuilder outlineBuilder(function);
    outlineBuilder.setInsertionPoint(function);
    sim::SimCodeUnitDeclOp::create(
        outlineBuilder, getSemanticLocation(endStrengthSource),
        reportCodeUnitID, scopeID, sim::EntryKind::Fork,
        outlineBuilder.getStringAttr(reportHierarchy),
        outlineBuilder.getStringAttr(
            "concurrent assertion end-of-simulation report"),
        outlineBuilder.getUnitAttr());
    Operation *clonedReport = report.function->clone();
    auto finalReport = cast<sim::SimFuncOp>(clonedReport);
    finalReport.setSymName(reportSymbol);
    finalReport->setAttr(
        "entry_kind",
        sim::EntryKindAttr::get(function.getContext(), sim::EntryKind::Fork));
    finalReport->setAttr("home_region",
                         sim::EventRegionAttr::get(function.getContext(),
                                                   sim::EventRegion::Reactive));
    finalReport->setAttr(
        "domain", sim::ExecutionDomainAttr::get(function.getContext(),
                                                sim::ExecutionDomain::Design));
    finalReport->setAttr("code_unit_id",
                         outlineBuilder.getI64IntegerAttr(reportCodeUnitID));
    sim::set<sim::metadata::HierarchicalName>(
        finalReport, outlineBuilder.getStringAttr(reportHierarchy));
    sim::mark<sim::metadata::ConcurrentEosReport>(finalReport);
    outlineBuilder.insert(clonedReport);

    Value context = function.getBody().front().getArgument(0);
    SmallVector<Value> captures{context};
    DenseMap<Value, unsigned> captureIndices;
    captureIndices.try_emplace(context, 0);
    SmallVector<unsigned> stateCaptureIndices;
    stateCaptureIndices.reserve(liveStateStorages.size());
    for (Value storage : liveStateStorages) {
      auto [entry, inserted] =
          captureIndices.try_emplace(storage, captures.size());
      if (inserted)
        captures.push_back(storage);
      stateCaptureIndices.push_back(entry->second);
    }
    std::optional<unsigned> countCaptureIndex;
    if (pendingCount) {
      auto [entry, inserted] =
          captureIndices.try_emplace(pendingCount, captures.size());
      if (inserted)
        captures.push_back(pendingCount);
      countCaptureIndex = entry->second;
    }
    std::optional<unsigned> actionStateCaptureIndex;
    if (actionStateStorage) {
      auto [entry, inserted] =
          captureIndices.try_emplace(actionStateStorage, captures.size());
      if (inserted)
        captures.push_back(actionStateStorage);
      actionStateCaptureIndex = entry->second;
    }
    SmallVector<unsigned> reportCaptureIndices;
    reportCaptureIndices.reserve(report.captures.size());
    for (Value capture : report.captures) {
      auto [entry, inserted] =
          captureIndices.try_emplace(capture, captures.size());
      if (inserted)
        captures.push_back(capture);
      reportCaptureIndices.push_back(entry->second);
    }
    SmallVector<Type> inputs;
    SmallVector<DictionaryAttr> argumentAttrs;
    for (auto [index, capture] : llvm::enumerate(captures)) {
      inputs.push_back(capture.getType());
      SmallVector<NamedAttribute> metadata;
      if (auto argument = dyn_cast<BlockArgument>(capture);
          argument && argument.getOwner() == &function.getBody().front()) {
        if (DictionaryAttr source =
                function.getArgAttrDict(argument.getArgNumber()))
          llvm::append_range(metadata, source);
      }
      if (metadata.empty())
        metadata.push_back(
            sim::named<sim::metadata::CaptureKind>(sim::CaptureKindAttr::get(
                function.getContext(), index == 0 ? sim::CaptureKind::Context
                                                  : sim::CaptureKind::Formal)));
      if (isa<sim::RefType>(capture.getType()) &&
          !isStaticallyAllocatedOverrideTarget(capture))
        metadata.push_back(sim::named<sim::metadata::AutomaticReferenceCapture>(
            builder.getUnitAttr()));
      argumentAttrs.push_back(builder.getDictionaryAttr(metadata));
    }

    std::string coordinatorSymbol =
        (function.getSymName() + ".$concurrent_eos." + Twine(node) + "." +
         spelling + suffix)
            .str();
    std::string coordinatorIdentity =
        (function.getSymName() + ".$concurrent_eos_identity." + Twine(node) +
         "." + spelling + suffix)
            .str();
    uint64_t coordinatorCodeUnitID = stableCodeUnitID(coordinatorIdentity);
    std::string coordinatorHierarchy =
        (Twine(parentHierarchy) + ".$concurrent_eos." + Twine(node) + "." +
         spelling + suffix)
            .str();
    sim::SimCodeUnitDeclOp::create(
        outlineBuilder, getSemanticLocation(endStrengthSource),
        coordinatorCodeUnitID, scopeID, sim::EntryKind::Final,
        outlineBuilder.getStringAttr(coordinatorHierarchy),
        outlineBuilder.getStringAttr(
            "concurrent assertion end-of-simulation coordinator"),
        outlineBuilder.getUnitAttr());
    SmallVector<NamedAttribute> attributes{
        sim::named<sim::metadata::Bindings>(outlineBuilder.getArrayAttr({})),
        outlineBuilder.getNamedAttr(
            "code_unit_id",
            outlineBuilder.getI64IntegerAttr(coordinatorCodeUnitID)),
        outlineBuilder.getNamedAttr("internal", outlineBuilder.getUnitAttr()),
        outlineBuilder.getNamedAttr(
            "home_region", sim::EventRegionAttr::get(function.getContext(),
                                                     sim::EventRegion::Active)),
        outlineBuilder.getNamedAttr(
            "domain", sim::ExecutionDomainAttr::get(
                          function.getContext(), sim::ExecutionDomain::Design)),
        sim::named<sim::metadata::HierarchicalName>(
            outlineBuilder.getStringAttr(coordinatorHierarchy)),
    };
    sim::SimFuncOp coordinator = sim::SimFuncOp::create(
        outlineBuilder, getSemanticLocation(endStrengthSource),
        coordinatorSymbol,
        FunctionType::get(function.getContext(), inputs, TypeRange{}),
        sim::EntryKind::Final, attributes, argumentAttrs);
    SymbolTable::setSymbolVisibility(coordinator,
                                     SymbolTable::Visibility::Private);
    ::talos::schedule::set<::talos::schedule::Field::ConcurrentEosCoordinator>(
        coordinator, builder.getUnitAttr());
    if (completionPassedOverride) {
      sim::mark<sim::metadata::ConcurrentEosForcedCompletion>(coordinator);
      sim::mark<sim::metadata::ConcurrentEosVacuous>(coordinator);
    }
    ::talos::schedule::set<::talos::schedule::Field::DetachedControls>(
        coordinator, builder.getUnitAttr());

    Block *current = &coordinator.getBody().front();
    OpBuilder coordinatorBuilder = OpBuilder::atBlockEnd(current);
    Value finalZero = arith::ConstantOp::create(
        coordinatorBuilder, getSemanticLocation(endStrengthSource), stateType,
        coordinatorBuilder.getI64IntegerAttr(0));
    auto spawnReport = [&](OpBuilder &reportBuilder) {
      SmallVector<Value> reportOperands;
      reportOperands.reserve(reportCaptureIndices.size() +
                             static_cast<size_t>(disableEpoch != nullptr));
      for (auto [capture, index] :
           llvm::zip_equal(report.captures, reportCaptureIndices)) {
        Value argument = coordinator.getBody().front().getArgument(index);
        reportOperands.push_back(argument);
        if (capture == disableEpoch || capture == killEpochStorage)
          reportOperands.push_back(sim::SimRefLoadOp::create(
              reportBuilder, report.location, stateType, argument));
      }
      sim::SimSpawnOp::create(reportBuilder, report.location,
                              finalReport.getSymNameAttr(), reportOperands,
                              ArrayAttr{}, ArrayAttr{});
    };
    if (countCaptureIndex) {
      // The automaton classifies every pending attempt using the strong
      // and weak rules of IEEE 1800-2023 16.12.2 (LRM 28847–28852).
      Location at = getSemanticLocation(endStrengthSource);
      Value count =
          sim::SimRefLoadOp::create(coordinatorBuilder, at, stateType,
                                    current->getArgument(*countCaptureIndex));
      Block *loop = new Block;
      BlockArgument remaining = loop->addArgument(stateType, at);
      Block *reportBlock = new Block;
      Block *done = new Block;
      coordinator.getBody().push_back(loop);
      coordinator.getBody().push_back(reportBlock);
      coordinator.getBody().push_back(done);
      cf::BranchOp::create(coordinatorBuilder, at, loop, ValueRange{count});

      coordinatorBuilder.setInsertionPointToEnd(loop);
      Value hasPending =
          arith::CmpIOp::create(coordinatorBuilder, at,
                                arith::CmpIPredicate::ne, remaining, finalZero);
      cf::CondBranchOp::create(coordinatorBuilder, at, hasPending, reportBlock,
                               ValueRange{}, done, ValueRange{});

      coordinatorBuilder.setInsertionPointToEnd(reportBlock);
      spawnReport(coordinatorBuilder);
      Value one =
          arith::ConstantOp::create(coordinatorBuilder, at, stateType,
                                    coordinatorBuilder.getI64IntegerAttr(1));
      Value next =
          arith::SubIOp::create(coordinatorBuilder, at, remaining, one);
      cf::BranchOp::create(coordinatorBuilder, at, loop, ValueRange{next});
      current = done;
    }
    Value live = finalZero;
    for (unsigned index : stateCaptureIndices) {
      Value alternative = sim::SimRefLoadOp::create(
          coordinatorBuilder, getSemanticLocation(endStrengthSource), stateType,
          current->getArgument(index));
      live = arith::OrIOp::create(coordinatorBuilder,
                                  getSemanticLocation(endStrengthSource), live,
                                  alternative);
    }
    Value permittedActions;
    if (actionStateCaptureIndex) {
      permittedActions = sim::SimRefLoadOp::create(
          coordinatorBuilder, getSemanticLocation(endStrengthSource), stateType,
          current->getArgument(*actionStateCaptureIndex));
      sim::mark<sim::metadata::ConcurrentAttemptActionStateLoad>(
          permittedActions.getDefiningOp());
    }
    for (uint64_t age = horizon; age-- > firstLiveAge;) {
      Block *reportBlock = new Block;
      Block *continuation = new Block;
      coordinator.getBody().push_back(reportBlock);
      coordinator.getBody().push_back(continuation);
      coordinatorBuilder.setInsertionPointToEnd(current);
      Value mask = arith::ConstantOp::create(
          coordinatorBuilder, getSemanticLocation(endStrengthSource), stateType,
          coordinatorBuilder.getI64IntegerAttr(uint64_t{1} << age));
      Value present = arith::AndIOp::create(
          coordinatorBuilder, getSemanticLocation(endStrengthSource), live,
          mask);
      Value active = arith::CmpIOp::create(
          coordinatorBuilder, getSemanticLocation(endStrengthSource),
          arith::CmpIPredicate::ne, present, finalZero);
      if (permittedActions) {
        Value permittedBits = arith::AndIOp::create(
            coordinatorBuilder, getSemanticLocation(endStrengthSource),
            permittedActions, mask);
        Value permitted = arith::CmpIOp::create(
            coordinatorBuilder, getSemanticLocation(endStrengthSource),
            arith::CmpIPredicate::ne, permittedBits, finalZero);
        active = arith::AndIOp::create(coordinatorBuilder,
                                       getSemanticLocation(endStrengthSource),
                                       active, permitted);
        sim::mark<sim::metadata::ConcurrentActionControl>(
            active.getDefiningOp());
      }
      cf::CondBranchOp::create(
          coordinatorBuilder, getSemanticLocation(endStrengthSource), active,
          reportBlock, ValueRange{}, continuation, ValueRange{});

      OpBuilder reportBuilder = OpBuilder::atBlockEnd(reportBlock);
      spawnReport(reportBuilder);
      cf::BranchOp::create(
          reportBuilder, getSemanticLocation(endStrengthSource), continuation);
      current = continuation;
    }
    OpBuilder returnBuilder = OpBuilder::atBlockEnd(current);
    sim::SimReturnOp::create(
        returnBuilder, getSemanticLocation(endStrengthSource), ValueRange{});

    sim::SimSpawnOp::create(builder, getSemanticLocation(endStrengthSource),
                            coordinator.getSymNameAttr(), captures, ArrayAttr{},
                            ArrayAttr{});
  }
  return success();
}

LogicalResult ConcurrentAssertionLowering::prepareAssertionLocals() {
  if (localInstance) {
    ArrayAttr typeAttrs =
        sim::get<sim::metadata::AssertionLocalTypes>(localInstance);
    if (!typeAttrs ||
        typeAttrs.size() != localInstance.getLocalVariableCount() ||
        localInstance.getLocalVariablePaths().size() != typeAttrs.size() ||
        localInstance.getLocalVariableHasInitializer().size() !=
            typeAttrs.size())
      return emitError(getSemanticLocation(localInstance))
                 << "assertion local-variable type inventory is malformed",
             failure();
    SmallVector<Operation *> instanceChildren = getChildren(localInstance);
    size_t initializerIndex = 1 + localInstance.getArgumentCount();
    for (auto [index, pathAttr, typeAttr, hasInitializer] :
         llvm::enumerate(localInstance.getLocalVariablePaths(), typeAttrs,
                         localInstance.getLocalVariableHasInitializer())) {
      auto path = dyn_cast<StringAttr>(pathAttr);
      auto type = dyn_cast<TypeAttr>(typeAttr);
      if (!path || !type || !sim::getPackedWidth(type.getValue()))
        return emitError(getSemanticLocation(localInstance))
                   << "bounded assertion locals require fixed packed types",
               failure();
      Operation *initializer = nullptr;
      if (hasInitializer != 0) {
        if (initializerIndex >= instanceChildren.size())
          return localInstance.emitError("missing assertion local initializer"),
                 failure();
        initializer = instanceChildren[initializerIndex++];
      } else if (std::optional<uint64_t> actual =
                     getLocalFormalArgument(localInstance, path.getValue())) {
        // IEEE 1800-2023 16.8.2, 16.12.19: an input local formal starts each
        // attempt with the value of its actual argument.
        initializer = instanceChildren[1 + *actual];
      }
      localIndices[path.getValue()] = locals.size();
      locals.push_back({path.getValue().str(), type.getValue(), initializer});
    }
    if (initializerIndex != instanceChildren.size())
      return localInstance.emitError(
                 "unexpected assertion instance operands after locals"),
             failure();
    // IEEE 1800-2023 16.8.2: an output or inout local formal of a nested
    // instance is copied to its actual, a local of the enclosing instance,
    // when the nested sequence matches. Nothing else can read or write that
    // actual while the single thread of this monitor is inside the nested
    // body, so the two can share one cell.
    for (semantic::SVAssertionInstanceExpressionOp nested :
         nestedLocalInstances) {
      SmallVector<Operation *> nestedChildren = getChildren(nested);
      for (Attribute pathAttr : nested.getLocalVariablePaths()) {
        StringRef path = cast<StringAttr>(pathAttr).getValue();
        std::optional<uint64_t> actual = getLocalFormalArgument(nested, path);
        auto reference =
            actual ? nestedChildren[1 + *actual]->getAttrOfType<StringAttr>(
                         "referenced_path")
                   : StringAttr{};
        auto target = reference ? localIndices.find(reference.getValue())
                                : localIndices.end();
        if (target == localIndices.end())
          return emitError(getSemanticLocation(nested))
                     << "bounded concurrent monitors require a nested "
                        "assertion "
                        "instance's locals to be formals whose actuals are "
                        "locals "
                        "of the enclosing instance",
                 failure();
        unsigned targetIndex = target->second;
        auto [existing, inserted] = localIndices.try_emplace(path, targetIndex);
        if (!inserted && existing->second != targetIndex)
          return emitError(getSemanticLocation(nested))
                     << "bounded concurrent monitors require one actual "
                        "local "
                        "for each local formal of a repeated assertion "
                        "instance",
                 failure();
        if (inserted)
          localAliases.emplace_back(path.str(), targetIndex);
      }
    }
  }
  return success();
}

void ConcurrentAssertionLowering::bindLocals(ArrayRef<Value> localValues) {
  for (auto [local, value] : llvm::zip_equal(locals, localValues)) {
    values[local.path] = value;
    lvalues.erase(local.path);
  }
  for (const auto &[path, index] : localAliases) {
    values[path] = localValues[index];
    lvalues.erase(path);
  }
}

FailureOr<SmallVector<Value>> ConcurrentAssertionLowering::initializeLocals() {
  SmallVector<Value> result;
  result.reserve(locals.size());
  for (LocalState &local : locals) {
    Value value = createDefaultValue(builder, location, local.type);
    if (!value)
      return failure();
    result.push_back(value);
  }
  for (auto [index, local] : llvm::enumerate(locals)) {
    if (!local.initializer)
      continue;
    bindLocals(result);
    FailureOr<Value> initialized = unit.lowerExpression(local.initializer);
    if (failed(initialized))
      return failure();
    FailureOr<Value> converted = unit.convert(
        *initialized, local.type, UnitLowering::isSignedNode(local.initializer),
        getSemanticLocation(local.initializer));
    if (failed(converted))
      return failure();
    result[index] = *converted;
  }
  return result;
}

FailureOr<SmallVector<Value>>
ConcurrentAssertionLowering::applyMatchItems(ArrayRef<Operation *> items,
                                             SmallVector<Value> localValues) {
  SmallVector<OutlinedMatchCall> calls;
  for (Operation *item : items) {
    auto assignment = dyn_cast<semantic::SVAssignmentExpressionOp>(item);
    SmallVector<Operation *> operands = getChildren(item);
    if (auto unary = dyn_cast<semantic::SVUnaryExpressionOp>(item)) {
      using Operator = semantic::SVUnaryOperator;
      Operator kind = unary.getOperatorKind();
      bool increment =
          kind == Operator::Preincrement || kind == Operator::Postincrement;
      bool decrement =
          kind == Operator::Predecrement || kind == Operator::Postdecrement;
      auto destination =
          operands.size() == 1
              ? dyn_cast<semantic::SVNamedValueExpressionOp>(operands.front())
              : semantic::SVNamedValueExpressionOp{};
      auto found = destination
                       ? localIndices.find(destination.getReferencedPath())
                       : localIndices.end();
      Location at = getSemanticLocation(item);
      if ((!increment && !decrement) || found == localIndices.end())
        return emitError(at)
                   << "assertion increment or decrement requires a local "
                      "variable",
               failure();
      // IEEE 1800-2023 16.10 and 16.11 (LRM 28189–28200, 28532–28539)
      // permit increment/decrement match items. The operand's new value
      // belongs to this attempt, including for the postfix form.
      unsigned index = found->second;
      FailureOr<Value> updated = unit.incrementOrDecrement(
          localValues[index], locals[index].type, increment,
          UnitLowering::isSignedNode(destination), at);
      if (failed(updated))
        return failure();
      localValues[index] = *updated;
      continue;
    }
    if (!assignment) {
      auto call = dyn_cast<semantic::SVCallExpressionOp>(item);
      if (!call)
        return emitError(getSemanticLocation(item))
                   << "bounded assertion local flow supports assignment "
                      "and subroutine-call match items",
               failure();
      bindLocals(localValues);
      FailureOr<OutlinedMatchCall> callback =
          outlineSampledMatchCall(call, node, [&](StringRef path) {
            return localIndices.contains(path);
          });
      if (failed(callback))
        return failure();
      guardReactiveCallback(
          callback->function, callback->captures, callback->location,
          sim::metadata::ConcurrentMatchCallKillEpoch::getNameStr());
      callback->captures = materializeReactiveCallbackCaptures(
          callback->captures, callback->location);
      calls.push_back(std::move(*callback));
      continue;
    }
    if (assignment.getHasTimingControl() || assignment.getOperatorKind() ||
        assignment.getAssignmentKind() !=
            semantic::SVAssignmentKind::Blocking ||
        operands.size() != 2)
      return emitError(getSemanticLocation(item))
                 << "bounded assertion local flow currently requires "
                    "simple blocking match assignments",
             failure();
    auto destination =
        dyn_cast<semantic::SVNamedValueExpressionOp>(operands.front());
    auto found = destination
                     ? localIndices.find(destination.getReferencedPath())
                     : localIndices.end();
    if (found == localIndices.end())
      return emitError(getSemanticLocation(item))
                 << "assertion match assignment does not target a local "
                    "variable",
             failure();
    bindLocals(localValues);
    FailureOr<Value> rhs = unit.lowerExpression(operands.back());
    if (failed(rhs))
      return failure();
    unsigned index = found->second;
    FailureOr<Value> converted = unit.convert(
        *rhs, locals[index].type, UnitLowering::isSignedNode(operands.back()),
        getSemanticLocation(item),
        UnitLowering::isSignedNode(operands.front()));
    if (failed(converted))
      return failure();
    localValues[index] = *converted;
  }
  if (failed(scheduleMatchCalls(calls, node)))
    return failure();
  return localValues;
}

LogicalResult ConcurrentAssertionLowering::run() {
  if (sim::has<sim::metadata::DefaultAssertionFailure>(op))
    return unit.emitDefaultAssertionFailure(op, location,
                                            "concurrent assertion");
  if (sim::has<sim::metadata::AssertionCoverageReport>(op)) {
    unit.emitAssertionCoverageHit(op, location);
    return success();
  }
  if (sim::has<sim::metadata::GlobalFutureResolver>(op))
    return unit.lowerGlobalFutureAssertionResolver(op);
  children = getChildren(op);

  // A property that only the automaton executes leaves the bounded monitor a
  // plain true property at its root, whose clock, disable, assertion control and
  // reports are those of the real one. See the automaton's loop below.
  auto restoreAutomatonProperty = llvm::scope_exit([&] {
    if (!automatonProperty)
      return;
    automatonProperty->moveBefore(automatonStub);
    automatonStub->erase();
  });
  {
    size_t propertyIndex =
        static_cast<size_t>(op.getHasDefaultDisable()) +
        static_cast<size_t>(op.getHasContextualClock().value_or(false)) +
        static_cast<size_t>(static_cast<bool>(op.getDefaultClockingSymbolAttr()));
    if (useAutomaton) {
      Operation *assertionClock =
          propertyIndex != 0 && (op.getHasContextualClock().value_or(false) ||
                                 op.getDefaultClockingSymbolAttr())
              ? children[propertyIndex - 1]
              : nullptr;
      // The wrappers the monitor reads stay in place above the real property.
      Operation *root = children[propertyIndex];
      while (true) {
        if (auto instance =
                dyn_cast<semantic::SVAssertionInstanceExpressionOp>(root)) {
          if (instance.getLocalVariableCount() != 0 ||
              !instance.getHasExpandedBody())
            break;
          root = getChildren(instance).front();
        } else if (auto simple =
                       dyn_cast<semantic::SVSimpleAssertionExprOp>(root)) {
          SmallVector<Operation *> nested = getChildren(simple);
          if (simple.getHasRepetition() || nested.size() != 1 ||
              !isa<semantic::SVAssertionInstanceExpressionOp>(nested.front()))
            break;
          root = nested.front();
        } else if (auto clocking =
                       dyn_cast<semantic::SVClockingAssertionExprOp>(root)) {
          SmallVector<Operation *> nested = getChildren(clocking);
          assertionClock = nested.front();
          root = nested.back();
        } else if (isa<semantic::SVDisableIffAssertionExprOp>(root)) {
          root = getChildren(root).back();
        } else {
          break;
        }
      }
      if (!assertionClock)
        return op.emitError("concurrent assertion has no resolved clock"),
               failure();
      FailureOr<PropertyAutomaton> compiled = compilePropertyAutomaton(
          children[propertyIndex],
          op.getAssertionKind() != semantic::SVAssertionKind::Assert &&
              op.getAssertionKind() != semantic::SVAssertionKind::Assume,
          [&](Operation *nestedClock) {
            return nestedClock == assertionClock ||
                   areEquivalentDirectClocks(nestedClock, assertionClock);
          });
      if (failed(compiled))
        return failure();
      automaton = std::move(*compiled);

      MLIRContext *semanticContext = op.getContext();
      OpBuilder stubBuilder(semanticContext);
      Attribute node = root->getAttr("node_id");
      Type bit = semantic::IntegralType::get(semanticContext, 1, false, false, 0,
                                             0, semantic::SVIntegralFlavor::Bit);
      OperationState literal(root->getLoc(),
                             semantic::SVIntegerLiteralOp::getOperationName());
      literal.addAttribute("node_id", node);
      literal.addAttribute("semantic_type", TypeAttr::get(bit));
      literal.addAttribute("is_signed", stubBuilder.getBoolAttr(false));
      literal.addAttribute("constant_value", stubBuilder.getStringAttr("1'b1"));
      literal.addRegion()->push_back(new Block());
      OperationState simple(root->getLoc(),
                            semantic::SVSimpleAssertionExprOp::getOperationName());
      simple.addAttribute("node_id", node);
      simple.addAttribute("has_repetition", stubBuilder.getBoolAttr(false));
      simple.addAttribute("is_null", stubBuilder.getBoolAttr(false));
      simple.addAttribute("repetition_is_unbounded",
                          stubBuilder.getBoolAttr(false));
      Block *simpleBody = new Block();
      simple.addRegion()->push_back(simpleBody);
      simpleBody->push_back(Operation::create(literal));
      automatonStub = Operation::create(simple);
      root->getBlock()->getOperations().insert(root->getIterator(), automatonStub);
      automatonProperty = root;
      automatonHolder = std::make_unique<Block>();
      root->moveBefore(automatonHolder.get(), automatonHolder->end());
      children = getChildren(op);
    }
  }

  proceduralAttempt =
      sim::has<sim::metadata::ProceduralAssertionAttempt>(function);
  proceduralStatement =
      op.getIsProcedural().value_or(false) &&
      op.getAssertionKind() != semantic::SVAssertionKind::Expect;
  auto referencesAutomaticStorage = [&](Operation *root) {
    bool found = false;
    root->walk<WalkOrder::PreOrder>([&](Operation *nested) -> WalkResult {
      StringRef path;
      if (auto named = dyn_cast<semantic::SVNamedValueExpressionOp>(nested))
        path = named.getReferencedPath();
      else if (auto hierarchical =
                   dyn_cast<semantic::SVHierarchicalValueExpressionOp>(nested))
        path = hierarchical.getReferencedPath();
      if (path.empty())
        return WalkResult::advance();
      Value storage = lvalues.lookup(path);
      if (storage && !isStaticallyAllocatedOverrideTarget(storage)) {
        found = true;
        return WalkResult::interrupt();
      }
      return WalkResult::advance();
    });
    return found;
  };
  if (proceduralStatement && !proceduralAttempt &&
      !op.getStartsOnCurrentClock().value_or(false)) {
    Operation *automaticDisable = nullptr;
    op->walk([&](semantic::SVDisableIffAssertionExprOp disabled) {
      SmallVector<Operation *> nested = getChildren(disabled);
      if (nested.size() == 2 && referencesAutomaticStorage(nested.front()))
        automaticDisable = nested.front();
    });
    if (automaticDisable)
      return emitError(getSemanticLocation(automaticDisable))
                 << "disable iff cannot asynchronously observe an automatic "
                    "variable",
             failure();
  }
  if (proceduralStatement && !proceduralAttempt &&
      !op.getStartsOnCurrentClock().value_or(false) &&
      op.getIsStaticTimeZeroEquivalent().value_or(false)) {
    bool requiresSavedValue = referencesAutomaticStorage(op);
    op->walk<WalkOrder::PreOrder>([&](Operation *nested) -> WalkResult {
      if (requiresSavedValue)
        return WalkResult::interrupt();
      if (auto constCast = nested->getAttrOfType<BoolAttr>("is_const_cast");
          constCast && constCast.getValue()) {
        requiresSavedValue = true;
        return WalkResult::interrupt();
      }
      return WalkResult::advance();
    });
    if (requiresSavedValue)
      return emitError(location)
                 << "time-zero procedural assertion with a future leading "
                    "clock requires unsupported queue-time saved values",
             failure();
    proceduralStatement = false;
  }
  if (proceduralAttempt) {
    auto referencePath =
        sim::get<sim::metadata::ProceduralAssertionEpochReference>(op);
    auto valuePath = sim::get<sim::metadata::ProceduralAssertionEpochValue>(op);
    Value reference =
        referencePath ? lvalues.lookup(referencePath.getValue()) : Value{};
    Value expected = valuePath ? values.lookup(valuePath.getValue()) : Value{};
    auto referenceType = reference ? dyn_cast<sim::RefType>(reference.getType())
                                   : sim::RefType{};
    if (!referenceType || !referenceType.getElementType().isInteger(64) ||
        !expected || !expected.getType().isInteger(64))
      return emitError(location)
                 << "procedural assertion attempt has no valid queue epoch",
             failure();
    Value current = sim::SimRefLoadOp::create(builder, location,
                                              builder.getI64Type(), reference);
    proceduralEpochCurrent = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, current, expected);
    // A labeled assertion's pending instances are also cleared by disabling
    // its label.
    Value labelReference =
        lvalues.lookup((referencePath.getValue() + ".label").str());
    Value labelExpected =
        values.lookup((valuePath.getValue() + ".label").str());
    if (labelReference && labelExpected) {
      Value labelCurrent = sim::SimRefLoadOp::create(
          builder, location, builder.getI64Type(), labelReference);
      Value labelUnchanged =
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                                labelCurrent, labelExpected);
      proceduralEpochCurrent = arith::AndIOp::create(
          builder, location, proceduralEpochCurrent, labelUnchanged);
    }
  }
  if (proceduralStatement && !proceduralAttempt) {
    // The queue epoch advances at every flush point once the whole process
    // is lowered (materializeProceduralAssertionFlushPoints).
    if (!proceduralAssertionEpoch) {
      Block &entry = function.getBody().front();
      OpBuilder entryBuilder = OpBuilder::atBlockBegin(&entry);
      Value zero = arith::ConstantOp::create(entryBuilder, location,
                                             entryBuilder.getI64Type(),
                                             entryBuilder.getI64IntegerAttr(0));
      proceduralAssertionEpoch = sim::SimRefAllocOp::create(
          entryBuilder, location,
          sim::RefType::get(function.getContext(), entryBuilder.getI64Type()),
          zero);
    }
    Value queuedEpoch = sim::SimRefLoadOp::create(
        builder, location, builder.getI64Type(), proceduralAssertionEpoch);
    std::string epochReferencePath =
        (function.getSymName() + ".$procedural_assertion_epoch.reference")
            .str();
    std::string epochValuePath =
        (function.getSymName() + ".$procedural_assertion_epoch.value").str();

    // IEEE 1800-2017 16.14.6.1 freezes const expressions and automatic
    // variables when a procedural assertion is queued. Preserve those values
    // explicitly; ordinary static design values remain references so the
    // outlined attempt samples their Preponed snapshots below.
    SmallVector<std::pair<Operation *, Value>> frozenExpressions;
    llvm::StringMap<Value> frozenAutomaticValues;
    LogicalResult captureResult = success();
    auto referencedPath = [](Operation *expression) -> StringRef {
      if (auto named = dyn_cast<semantic::SVNamedValueExpressionOp>(expression))
        return named.getReferencedPath();
      if (auto hierarchical =
              dyn_cast<semantic::SVHierarchicalValueExpressionOp>(expression))
        return hierarchical.getReferencedPath();
      return {};
    };
    op->walk<WalkOrder::PreOrder>([&](Operation *nested) -> WalkResult {
      if (failed(captureResult))
        return WalkResult::interrupt();

      BoolAttr constCast = nested->getAttrOfType<BoolAttr>("is_const_cast");
      bool freeze = constCast && constCast.getValue();
      StringRef automaticPath;
      if (freeze) {
        SmallVector<Operation *> operands = getChildren(nested);
        if (operands.size() == 1) {
          StringRef path = referencedPath(operands.front());
          Value storage = lvalues.lookup(path);
          if (storage && !isStaticallyAllocatedOverrideTarget(storage))
            automaticPath = path;
        }
      }
      if (!freeze) {
        StringRef path = referencedPath(nested);
        if (!path.empty()) {
          Value storage = lvalues.lookup(path);
          freeze = storage && !isStaticallyAllocatedOverrideTarget(storage);
          if (freeze)
            automaticPath = path;
        }
      }
      if (!freeze)
        return WalkResult::advance();

      Value frozen;
      if (!automaticPath.empty())
        frozen = frozenAutomaticValues.lookup(automaticPath);
      if (!frozen) {
        FailureOr<Value> value = unit.lowerExpression(nested);
        if (failed(value)) {
          captureResult = failure();
          return WalkResult::interrupt();
        }
        frozen = unit.cloneSequentialValue(*value, getSemanticLocation(nested));
        if (!automaticPath.empty())
          frozenAutomaticValues.try_emplace(automaticPath, frozen);
      }
      Type type = frozen.getType();
      if (isa<sim::RefType, sim::ArgumentRefType, sim::ManagedRefType,
              sim::NetType, sim::DriverType, sim::ReferencePathType>(type)) {
        emitError(getSemanticLocation(nested))
            << "procedural assertion saved expression has unsupported "
               "reference-valued type "
            << type;
        captureResult = failure();
        return WalkResult::interrupt();
      }
      frozenExpressions.emplace_back(nested, frozen);
      return WalkResult::skip();
    });
    if (failed(captureResult))
      return failure();

    auto nodeAttr = op->getAttrOfType<IntegerAttr>("node_id");
    uint64_t node = nodeAttr ? nodeAttr.getValue().getZExtValue() : 0;
    std::string identity =
        (function.getSymName() + ".$procedural_assertion." + Twine(node)).str();
    auto previousCodeUnit = sim::get<sim::metadata::ForkCodeUnitId>(op);
    auto previousEpochReference =
        sim::get<sim::metadata::ProceduralAssertionEpochReference>(op);
    auto previousEpochValue =
        sim::get<sim::metadata::ProceduralAssertionEpochValue>(op);
    sim::set<sim::metadata::ForkCodeUnitId>(
        op, builder.getI64IntegerAttr(stableCodeUnitID(identity)));
    sim::mark<sim::metadata::ProceduralAssertionAttempt>(op);
    sim::set<sim::metadata::ProceduralAssertionEpochReference>(
        op, builder.getStringAttr(epochReferencePath));
    sim::set<sim::metadata::ProceduralAssertionEpochValue>(
        op, builder.getStringAttr(epochValuePath));
    SmallVector<std::pair<StringRef, Value>> epochCaptures{
        {epochReferencePath, proceduralAssertionEpoch},
        {epochValuePath, queuedEpoch},
    };
    std::string labelReferencePath = epochReferencePath + ".label";
    std::string labelValuePath = epochValuePath + ".label";
    if (auto label = proceduralAssertionLabels.find(op);
        label != proceduralAssertionLabels.end()) {
      Value labelEpoch =
          unit.getProceduralAssertionLabelEpoch(label->second, location);
      epochCaptures.emplace_back(labelReferencePath, labelEpoch);
      epochCaptures.emplace_back(labelValuePath,
                                 sim::SimRefLoadOp::create(builder, location,
                                                           builder.getI64Type(),
                                                           labelEpoch));
    }
    FailureOr<std::pair<sim::SimFuncOp, SmallVector<Value>>> attempt =
        unit.outlineForkBranch(op, node, /*branchIndex=*/48,
                               /*captureReferences=*/true, frozenExpressions,
                               /*globalFutureCurrentCaptures=*/{},
                               epochCaptures);
    sim::remove<sim::metadata::ProceduralAssertionAttempt>(op);
    if (previousEpochReference)
      sim::set<sim::metadata::ProceduralAssertionEpochReference>(
          op, previousEpochReference);
    else
      sim::remove<sim::metadata::ProceduralAssertionEpochReference>(op);
    if (previousEpochValue)
      sim::set<sim::metadata::ProceduralAssertionEpochValue>(
          op, previousEpochValue);
    else
      sim::remove<sim::metadata::ProceduralAssertionEpochValue>(op);
    if (previousCodeUnit)
      sim::set<sim::metadata::ForkCodeUnitId>(op, previousCodeUnit);
    else
      sim::remove<sim::metadata::ForkCodeUnitId>(op);
    if (failed(attempt))
      return failure();
    attempt->first->setAttr(
        "home_region",
        sim::EventRegionAttr::get(function.getContext(), monitorHomeRegion));
    attempt->first->setAttr(
        "domain", sim::ExecutionDomainAttr::get(function.getContext(),
                                                sim::ExecutionDomain::Design));
    // IEEE 1800-2023 16.14.6.4: once matured, an attempt is not affected by
    // any disable, and it is no child of the queuing process for wait fork.
    // A pending instance is flushed through its queue epoch instead.
    ::talos::schedule::set<::talos::schedule::Field::DetachedControls>(
        attempt->first, builder.getUnitAttr());
    sim::SimSpawnOp::create(builder, location, attempt->first.getSymNameAttr(),
                            attempt->second, ArrayAttr{}, ArrayAttr{});
    return success();
  }

  expect = op.getAssertionKind() == semantic::SVAssertionKind::Expect;
  expectMonitor = sim::has<sim::metadata::ExpectMonitor>(op);
  if (expect && !expectMonitor) {
    size_t actionCount = static_cast<size_t>(op.getHasPassAction()) +
                         static_cast<size_t>(op.getHasFailAction());
    if (children.size() <= actionCount)
      return op.emitError("malformed expect statement inventory"), failure();

    Value zero = arith::ConstantOp::create(
        builder, location, builder.getI1Type(), builder.getBoolAttr(false));
    Value resultStorage = sim::SimRefAllocOp::create(
        builder, location,
        sim::RefType::get(function.getContext(), builder.getI1Type()), zero);
    Value completed = sim::SimEventCreateOp::create(
        builder, location, sim::EventType::get(function.getContext()));

    auto nodeAttr = op->getAttrOfType<IntegerAttr>("node_id");
    uint64_t node = nodeAttr ? nodeAttr.getValue().getZExtValue() : 0;
    uint64_t occurrence = nextForkOrdinal;
    std::string donePath =
        (function.getSymName() + ".$expect_done." + Twine(node)).str();
    std::string resultPath =
        (function.getSymName() + ".$expect_result." + Twine(node)).str();
    std::string identity = (function.getSymName() + ".$expect_monitor." +
                            Twine(node) + "." + Twine(occurrence))
                               .str();

    bool hasDisable = false;
    op->walk([&](semantic::SVDisableIffAssertionExprOp) { hasDisable = true; });
    std::string cancelledPath = resultPath + ".cancelled";
    std::string watcherPath = resultPath + ".watcher";
    Value cancelled, watcherStorage;
    SmallVector<std::pair<StringRef, Value>> cancellationCaptures;
    if (hasDisable) {
      cancelled = sim::SimRefAllocOp::create(
          builder, location,
          sim::RefType::get(function.getContext(), builder.getI1Type()),
          arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                    builder.getBoolAttr(false)));
      Type process = sim::ProcessType::get(function.getContext());
      watcherStorage = sim::SimRefAllocOp::create(
          builder, location, sim::RefType::get(function.getContext(), process),
          sim::SimProcessNullOp::create(builder, location, process));
      cancellationCaptures.emplace_back(cancelledPath, cancelled);
      cancellationCaptures.emplace_back(watcherPath, watcherStorage);
    }

    auto previousCodeUnit = sim::get<sim::metadata::ForkCodeUnitId>(op);
    auto previousCaptures = sim::get<sim::metadata::CalleeCaptures>(op);
    sim::set<sim::metadata::ForkCodeUnitId>(
        op, builder.getI64IntegerAttr(stableCodeUnitID(identity)));
    sim::mark<sim::metadata::ExpectMonitor>(op);
    sim::set<sim::metadata::ExpectDonePath>(op,
                                            builder.getStringAttr(donePath));
    sim::set<sim::metadata::ExpectResultPath>(
        op, builder.getStringAttr(resultPath));
    SmallVector<Attribute> capturePaths;
    if (previousCaptures)
      llvm::append_range(capturePaths, previousCaptures);
    capturePaths.push_back(builder.getStringAttr(donePath));
    capturePaths.push_back(builder.getStringAttr(resultPath));
    sim::set<sim::metadata::CalleeCaptures>(op,
                                            builder.getArrayAttr(capturePaths));
    Value previousDoneValue = values.lookup(donePath);
    Value previousResultLValue = lvalues.lookup(resultPath);
    values[donePath] = completed;
    lvalues[resultPath] = resultStorage;
    FailureOr<std::pair<sim::SimFuncOp, SmallVector<Value>>> monitor =
        unit.outlineForkBranch(op, node, /*branchIndex=*/16,
                               /*captureReferences=*/true, {}, {},
                               cancellationCaptures);
    if (previousDoneValue)
      values[donePath] = previousDoneValue;
    else
      values.erase(donePath);
    if (previousResultLValue)
      lvalues[resultPath] = previousResultLValue;
    else
      lvalues.erase(resultPath);
    sim::remove<sim::metadata::ExpectMonitor>(op);
    sim::remove<sim::metadata::ExpectDonePath>(op);
    sim::remove<sim::metadata::ExpectResultPath>(op);
    if (previousCaptures)
      sim::set<sim::metadata::CalleeCaptures>(op, previousCaptures);
    else
      sim::remove<sim::metadata::CalleeCaptures>(op);
    if (previousCodeUnit)
      sim::set<sim::metadata::ForkCodeUnitId>(op, previousCodeUnit);
    else
      sim::remove<sim::metadata::ForkCodeUnitId>(op);
    if (failed(monitor))
      return failure();
    sim::mark<sim::metadata::ExpectMonitorActor>(monitor->first);
    sim::SimSpawnOp::create(builder, location, monitor->first.getSymNameAttr(),
                            monitor->second, ArrayAttr{}, ArrayAttr{});

    Block *completionWait = nullptr;
    if (hasDisable) {
      completionWait = unit.addBlock();
      unit.emitBranch(completionWait);
      unit.setCurrent(completionWait);
    }
    Block *completedBlock = unit.addBlock();
    auto completion = sim::SimSuspendEventOp::create(
        builder, location, completed, ValueRange{},
        schedule::ContinuationSiteAttr{},
        sim::EventRegionAttr::get(function.getContext(),
                                  sim::EventRegion::Reactive),
        completedBlock);
    nonFlushingSuspensions.insert(completion);
    unit.setCurrent(completedBlock);
    if (hasDisable) {
      Type process = sim::ProcessType::get(function.getContext());
      Value watcher =
          sim::SimRefLoadOp::create(builder, location, process, watcherStorage);
      Value noWatcher =
          sim::SimProcessNullOp::create(builder, location, process);
      Block *stop = unit.addBlock();
      Block *checkCancelled = unit.addBlock();
      Value absent =
          sim::SimProcessEqualOp::create(builder, location, watcher, noWatcher);
      cf::CondBranchOp::create(builder, location, absent, checkCancelled,
                               ValueRange{}, stop, ValueRange{});
      unit.setCurrent(stop);
      sim::SimProcessControlOp::create(
          builder, location, sim::ProcessControlKind::Kill, watcher,
          ValueRange{}, schedule::ContinuationSiteAttr{}, checkCancelled);
      unit.setCurrent(checkCancelled);
      // Expect unblocks only on success or failure (IEEE 1800-2023 16.17,
      // LRM 32694–32697). A disabled attempt produces neither result
      // (16.12, LRM 28825–28829), so the caller remains blocked.
      Value suppressed = sim::SimRefLoadOp::create(
          builder, location, builder.getI1Type(), cancelled);
      Block *report = unit.addBlock();
      cf::CondBranchOp::create(builder, location, suppressed, completionWait,
                               ValueRange{}, report, ValueRange{});
      unit.setCurrent(report);
    }
    Value passed = sim::SimRefLoadOp::create(
        builder, location, builder.getI1Type(), resultStorage);
    Block *passBlock = unit.addBlock();
    Block *failBlock = unit.addBlock();
    Block *mergeBlock = unit.addBlock();
    cf::CondBranchOp::create(builder, location, passed, passBlock, ValueRange{},
                             failBlock, ValueRange{});
    size_t actionBase = children.size() - actionCount;
    unit.setCurrent(passBlock);
    unit.emitAssertionCoverageHit(op, location);
    if (op.getHasPassAction() &&
        failed(unit.lowerStatement(children[actionBase])))
      return failure();
    unit.emitBranch(mergeBlock);
    unit.setCurrent(failBlock);
    if (op.getHasFailAction()) {
      if (failed(unit.lowerStatement(
              children[actionBase + op.getHasPassAction()])))
        return failure();
    } else if (failed(
                   unit.emitDefaultAssertionFailure(op, location, "expect"))) {
      return failure();
    }
    unit.emitBranch(mergeBlock);
    unit.setCurrent(mergeBlock);
    return success();
  }

  cover = op.getAssertionKind() == semantic::SVAssertionKind::CoverProperty ||
          op.getAssertionKind() == semantic::SVAssertionKind::CoverSequence;
  coverSequence =
      op.getAssertionKind() == semantic::SVAssertionKind::CoverSequence;
  assertion = op.getAssertionKind() == semantic::SVAssertionKind::Assert ||
              op.getAssertionKind() == semantic::SVAssertionKind::Assume;
  observable = assertion || cover;
  if (!observable && !expectMonitor &&
      op.getAssertionKind() != semantic::SVAssertionKind::Restrict) {
    emitError(location)
        << "expect statements are not executable by the bounded concurrent "
           "monitor";
    return failure();
  }

  // A source assertion label arrives as a synthetic named block. Preserve its
  // prepared stable identity for assertion-control selection without turning
  // it into a procedural control activation across clock waits. Unlabeled
  // assertions selected through a module scope carry their prepared identity
  // directly on the directive.
  assertionControlID = sim::get<sim::metadata::AssertionControlTargetId>(op);
  if (auto block =
          dyn_cast_or_null<semantic::SVBlockStatementOp>(op->getParentOp())) {
    if (auto path = block.getBlockPathAttr())
      sim::set<sim::metadata::AssertionPath>(function, path);
    if (auto target = sim::get<sim::metadata::ControlTargetId>(block)) {
      sim::set<sim::metadata::AssertionTargetId>(function, target);
      if (!assertionControlID)
        assertionControlID = target;
    }
  }
  if (assertionControlID)
    sim::set<sim::metadata::AssertionTargetId>(function, assertionControlID);
  attemptControlled =
      !expectMonitor && sim::has<sim::metadata::AssertionControlled>(op);
  killControlled =
      !expectMonitor && sim::has<sim::metadata::AssertionKillControlled>(op);
  actionControlled = sim::has<sim::metadata::AssertionActionControlled>(op);
  if ((attemptControlled || killControlled || actionControlled) &&
      (!assertionControlID ||
       !assertionControlID.getValue().isStrictlyPositive()))
    return emitError(location)
               << "concurrent assertion has no prepared control ID",
           failure();

  if (op.getHasDefaultDisable()) {
    if (children.empty())
      return op.emitError("missing resolved default disable expression"),
             failure();
    disable = children[prefix++];
  }
  Operation *contextualClock = nullptr;
  if (op.getHasContextualClock().value_or(false)) {
    if (prefix >= children.size() ||
        !isa<semantic::SVSignalEventControlOp, semantic::SVEventListControlOp>(
            children[prefix]))
      return op.emitError("missing resolved contextual clock event"), failure();
    contextualClock = children[prefix++];
  }
  Operation *defaultClock = nullptr;
  if (op.getDefaultClockingSymbolAttr()) {
    if (prefix >= children.size() ||
        !isa<semantic::SVSignalEventControlOp, semantic::SVEventListControlOp>(
            children[prefix]))
      return op.emitError("missing resolved default clock event"), failure();
    defaultClock = children[prefix++];
  }
  size_t expected = prefix + 1 + static_cast<size_t>(op.getHasPassAction()) +
                    static_cast<size_t>(op.getHasFailAction());
  if (children.size() != expected)
    return op.emitError("malformed concurrent assertion inventory"), failure();

  children[prefix]->walk<WalkOrder::PreOrder>(
      [&](semantic::SVAssertionInstanceExpressionOp instance) {
        if (instance.getLocalVariableCount() == 0)
          return;
        if (!localInstance)
          localInstance = instance;
        else
          nestedLocalInstances.push_back(instance);
      });
  // Match calls run once per matching attempt (IEEE 1800-2023 16.11,
  // LRM 28568–28571). The one-shot expect monitor owns its only attempt.
  // A concurrent property uses the per-attempt monitor even without locals.
  bool matchItems = false;
  children[prefix]->walk(
      [&](semantic::SVSequenceWithMatchExprOp) { matchItems = true; });
  localMonitor = localInstance || (matchItems && !expectMonitor);

  property = unwrapAssertionInstance(children[prefix]);
  if (!property)
    return op.emitError("recursive, local-variable, or malformed assertion "
                        "instances are not executable by the bounded AOT "
                        "monitor"),
           failure();

  clock = contextualClock ? contextualClock : defaultClock;
  if (auto clocking = dyn_cast<semantic::SVClockingAssertionExprOp>(property)) {
    SmallVector<Operation *> clocked = getChildren(clocking);
    if (clocked.size() != 2)
      return clocking.emitError("malformed clocked assertion"), failure();
    clock = clocked.front();
    property = unwrapAssertionInstance(clocked.back());
  }
  // IEEE 1800-2017 16.12: `disable iff` attaches to a property_expr, and that
  // property_expr may itself carry the clocking event -- the 16.14.1 example
  // writes `disable iff (a==2) @(posedge clk) not (b ##1 c)`. Evaluation of
  // the disabled property_spec is otherwise that of the property_expr, so take
  // the clock from inside the disable.
  if (!clock) {
    if (auto disabled =
            dyn_cast_or_null<semantic::SVDisableIffAssertionExprOp>(property)) {
      SmallVector<Operation *> nested = getChildren(disabled);
      if (nested.size() != 2)
        return disabled.emitError("malformed disable iff assertion"), failure();
      if (auto clocking = dyn_cast_or_null<semantic::SVClockingAssertionExprOp>(
              unwrapAssertionInstance(nested.back()))) {
        SmallVector<Operation *> clocked = getChildren(clocking);
        if (clocked.size() != 2)
          return clocking.emitError("malformed clocked assertion"), failure();
        disable = nested.front();
        clock = clocked.front();
        property = unwrapAssertionInstance(clocked.back());
      }
    }
  }
  if (!clock)
    return op.emitError("concurrent assertion has no resolved clock"),
           failure();
  auto clockEvent = dyn_cast<semantic::SVSignalEventControlOp>(clock);
  SmallVector<Operation *> clockChildren =
      clockEvent ? getChildren(clockEvent) : SmallVector<Operation *>{};
  size_t expectedClockChildren = clockEvent && clockEvent.getHasIff() ? 2 : 1;
  // IEEE 1800-2023 F.3.1: `e1 or e2` and `e1, e2` tick when any member event
  // occurs, once per time step. The suspension watches the members together, so
  // a list of direct signal events needs no further handling by the monitor.
  if (auto list = dyn_cast<semantic::SVEventListControlOp>(clock)) {
    clockEventList = llvm::all_of(getChildren(list), [](Operation *member) {
      auto event = dyn_cast<semantic::SVSignalEventControlOp>(member);
      if (!event)
        return false;
      SmallVector<Operation *> children = getChildren(event);
      return children.size() == (event.getHasIff() ? 2u : 1u) &&
             isAddressableExpression(children.front());
    });
  }
  if (!clockEventList &&
      (!clockEvent || clockChildren.size() != expectedClockChildren ||
       !isAddressableExpression(clockChildren.front())))
    return emitError(getSemanticLocation(clock))
               << "AOT concurrent monitors currently require one direct "
                  "signal edge clock with an optional executable iff "
                  "condition",
           failure();

  if (auto disabled =
          dyn_cast_or_null<semantic::SVDisableIffAssertionExprOp>(property)) {
    SmallVector<Operation *> nested = getChildren(disabled);
    if (nested.size() != 2)
      return disabled.emitError("malformed disable iff assertion"), failure();
    disable = nested.front();
    property = unwrapAssertionInstance(nested.back());
  }
  if (!property)
    return op.emitError("disable iff wraps an unsupported assertion instance"),
           failure();

  property->walk([&](semantic::SVCallExpressionOp call) {
    if (isGlobalFutureSampledFunction(call.getCalleeName()))
      globalFutureCalls.push_back(call);
  });

  if (!globalFutureCalls.empty()) {
    if (expect || cover)
      return emitError(getSemanticLocation(property))
                 << "global-future sampled values are not lowered through "
                    "expect or coverage monitors",
             failure();
    if (localMonitor)
      return emitError(getSemanticLocation(property))
                 << "global-future sampled values cannot be combined with "
                    "assertion locals or match items",
             failure();
    if (actionControlled)
      return emitError(location)
                 << "global-future delayed actions do not yet support "
                    "dynamic assertion action-control selection",
             failure();

    FailureOr<GlobalFuturePropertyPlan> futurePlan =
        compileGlobalFutureProperty(property, clock);
    if (failed(futurePlan))
      return emitError(getSemanticLocation(property))
                 << "global-future sampled values currently require a "
                    "one-cycle Boolean property/sequence or implication "
                    "with a one-cycle consequent and no match items",
             failure();

    auto spawnResolver =
        [&](ArrayRef<std::pair<Operation *, Value>> expressionCaptures,
            ArrayRef<std::pair<Operation *, Value>> futureCurrentCaptures,
            ArrayRef<std::pair<StringRef, Value>> vacuityCapture = {})
        -> LogicalResult {
      auto nodeAttr = op->getAttrOfType<IntegerAttr>("node_id");
      uint64_t node = nodeAttr ? nodeAttr.getValue().getZExtValue() : 0;
      bool vacuous = !vacuityCapture.empty();
      std::string identity =
          (function.getSymName() + ".$global_future_resolver." + Twine(node) +
           (vacuous ? ".vacuous" : ""))
              .str();
      auto previousCodeUnit = sim::get<sim::metadata::ForkCodeUnitId>(op);
      auto previousCaptures = sim::get<sim::metadata::CalleeCaptures>(op);
      SmallVector<Attribute> capturePaths;
      if (previousCaptures)
        llvm::append_range(capturePaths, previousCaptures);
      // The resolved global clock is carried by frozen call metadata rather
      // than a named-value child, so make its descriptor binding explicit in
      // the outlined resolver inventory.
      if (auto path = globalFutureCalls.front()->getAttrOfType<StringAttr>(
              clockingEventPathAttrName))
        capturePaths.push_back(path);
      sim::set<sim::metadata::CalleeCaptures>(
          op, builder.getArrayAttr(capturePaths));
      sim::set<sim::metadata::ForkCodeUnitId>(
          op, builder.getI64IntegerAttr(stableCodeUnitID(identity)));
      sim::mark<sim::metadata::GlobalFutureResolver>(op);
      FailureOr<std::pair<sim::SimFuncOp, SmallVector<Value>>> resolver =
          unit.outlineForkBranch(op, node, vacuous ? 33 : 32,
                                 /*captureReferences=*/true, expressionCaptures,
                                 futureCurrentCaptures, vacuityCapture);
      sim::remove<sim::metadata::GlobalFutureResolver>(op);
      if (previousCaptures)
        sim::set<sim::metadata::CalleeCaptures>(op, previousCaptures);
      else
        sim::remove<sim::metadata::CalleeCaptures>(op);
      if (previousCodeUnit)
        sim::set<sim::metadata::ForkCodeUnitId>(op, previousCodeUnit);
      else
        sim::remove<sim::metadata::ForkCodeUnitId>(op);
      if (failed(resolver))
        return failure();
      sim::mark<sim::metadata::GlobalFutureResolver>(resolver->first);
      ::talos::schedule::set<::talos::schedule::Field::DetachedControls>(
          resolver->first, builder.getUnitAttr());
      ::talos::schedule::set<::talos::schedule::Field::PrimeOnSpawn>(
          resolver->first, builder.getUnitAttr());
      resolver->first->setAttr(
          "home_region",
          sim::EventRegionAttr::get(function.getContext(), monitorHomeRegion));
      sim::SimSpawnOp::create(builder, location,
                              resolver->first.getSymNameAttr(),
                              resolver->second, ArrayAttr{}, ArrayAttr{});
      return success();
    };

    Value pending, killEpoch;
    if (futurePlan->nonoverlapped) {
      Value no = arith::ConstantIntOp::create(builder, location, 0, 1);
      pending = sim::SimRefAllocOp::create(
          builder, location,
          sim::RefType::get(builder.getContext(), no.getType()), no);
      if (killControlled) {
        Value context = function.getBody().front().getArgument(0);
        Value epoch = sim::SimAssertionKillEpochOp::create(
            builder, location, builder.getI64Type(), context,
            assertionControlID);
        killEpoch = sim::SimRefAllocOp::create(
            builder, location,
            sim::RefType::get(builder.getContext(), epoch.getType()), epoch);
      }
      if (disable) {
        Location at = getSemanticLocation(disable);
        FailureOr<Value> condition = unit.lowerExpression(disable);
        if (failed(condition))
          return failure();
        FailureOr<Value> initial = unit.truthValue(*condition, at);
        FailureOr<Value> observer = unit.bindObserver(disable);
        if (failed(initial) || failed(observer))
          return failure();
        auto binding = observer->getDefiningOp<sim::SimObserverBindOp>();
        if (!binding)
          return emitError(at) << "disable iff expression has no observer",
                 failure();
        for (Value capture : binding.getValues())
          if (isa<sim::RefType>(capture.getType()) &&
              !isStaticallyAllocatedOverrideTarget(capture))
            return emitError(at)
                       << "disable iff cannot observe an automatic variable",
                   failure();
        appendObserverRequest(function, concurrentCancelObserverRequestAttrName,
                              binding.getEvaluatorAttr());
        size_t payloadIndex = binding.getValues().size() + 2;
        makeDisableActor(
            function->getParentOfType<sim::SimDesignOp>(), disable, binding,
            *initial, "future_cancel", sim::EventRegion::Active, {pending},
            [&](OpBuilder &actor, Block &entry) {
              Value cleared = arith::ConstantIntOp::create(actor, at, 0, 1);
              sim::SimRefStoreOp::create(actor, at, cleared,
                                         entry.getArgument(payloadIndex));
            });
      }
    }
    Block *wait = unit.addBlock();
    unit.emitBranch(wait);
    Block *sample = unit.addBlock();
    unit.setCurrent(wait);
    if (failed(unit.emitEventSuspend(clock, sample)))
      return failure();
    wait->getTerminator()->setAttr(
        "resume_region",
        sim::EventRegionAttr::get(function.getContext(), monitorResumeRegion));
    unit.setCurrent(sample);
    Value attemptEnabled = queryAttemptEnabledForCoverage();
    emitEvaluationCoverageHit(attemptEnabled);

    Value handoff;
    if (pending) {
      handoff = sim::SimRefLoadOp::create(builder, location,
                                          builder.getI1Type(), pending);
      sim::SimRefStoreOp::create(
          builder, location,
          arith::ConstantIntOp::create(builder, location, 0, 1), pending);
      if (killEpoch) {
        Value context = function.getBody().front().getArgument(0);
        auto epoch = sim::SimAssertionKillEpochOp::create(
            builder, location, builder.getI64Type(), context,
            assertionControlID);
        sim::mark<sim::metadata::ConcurrentKillEpochCheck>(epoch);
        Value previous = sim::SimRefLoadOp::create(
            builder, location, builder.getI64Type(), killEpoch);
        Value survived = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::eq, epoch, previous);
        handoff = arith::AndIOp::create(builder, location, handoff, survived);
        sim::SimRefStoreOp::create(builder, location, epoch, killEpoch);
      }
    }
    Block *spawn = sample;
    if (disable) {
      FailureOr<Value> disabledValue = unit.lowerExpression(disable);
      if (failed(disabledValue))
        return failure();
      FailureOr<Value> disabled =
          unit.truthValue(*disabledValue, getSemanticLocation(disable));
      if (failed(disabled))
        return failure();
      spawn = unit.addBlock();
      cf::CondBranchOp::create(builder, getSemanticLocation(disable), *disabled,
                               wait, ValueRange{}, spawn, ValueRange{});
      unit.setCurrent(spawn);
    }
    Block *newAttempt = nullptr;
    if (pending) {
      // IEEE 1800-2023 16.9.3 (LRM 27223–27252) ends a matched
      // attempt at the nonoverlapped consequent clock, even though its
      // result is reported at the following global clock.
      newAttempt = unit.addBlock();
      Block *startResolver = unit.addBlock();
      cf::CondBranchOp::create(builder, location, handoff, startResolver,
                               ValueRange{}, newAttempt, ValueRange{});
      unit.setCurrent(startResolver);
    } else {
      ensureAttemptEnabled(attemptEnabled);
      if (attemptEnabled) {
        Block *enabledSpawn = unit.addBlock();
        cf::CondBranchOp::create(builder, location, attemptEnabled,
                                 enabledSpawn, ValueRange{}, wait,
                                 ValueRange{});
        unit.setCurrent(enabledSpawn);
      }
    }

    SmallVector<std::pair<Operation *, Value>> expressionCaptures;
    SmallVector<std::pair<Operation *, Value>> futureCurrentCaptures;
    {
      // The endpoint itself resumes in Observed, but every property operand is
      // sampled in Preponed at that assertion clock. Keep disable iff above on
      // its required unsampled path, then use the ordinary assertion sampling
      // context for both current-only fragments and the transition baseline.
      bool savedSampleAssertionValues = sampleAssertionValues;
      Operation *savedSampledClock = activeSampledClock;
      sampleAssertionValues = true;
      activeSampledClock = clock;
      llvm::scope_exit restoreSampling([&] {
        sampleAssertionValues = savedSampleAssertionValues;
        activeSampledClock = savedSampledClock;
      });

      SmallVector<Operation *> predicateRoots;
      auto appendAlternativeRoots = [&](ArrayRef<FixedSequence> alternatives) {
        for (const FixedSequence &alternative : alternatives) {
          const FixedSequenceAge &age = alternative.ages.front();
          llvm::append_range(predicateRoots, age.predicates);
          llvm::append_range(predicateRoots, age.negatedPredicates);
          for (const FixedSequenceAge::CaseGuard &guard : age.caseGuards) {
            predicateRoots.push_back(guard.selector);
            predicateRoots.push_back(guard.label);
          }
        }
      };
      if (futurePlan->implication) {
        if (!futurePlan->nonoverlapped)
          appendAlternativeRoots(futurePlan->antecedent);
        appendAlternativeRoots(futurePlan->consequent);
      } else {
        appendAlternativeRoots(futurePlan->property);
      }

      DenseMap<Operation *, bool> containsFutureCache;
      std::function<bool(Operation *)> containsFuture = [&](Operation *node) {
        if (auto found = containsFutureCache.find(node);
            found != containsFutureCache.end())
          return found->second;
        if (auto call = dyn_cast<semantic::SVCallExpressionOp>(node);
            call && isGlobalFutureSampledFunction(call.getCalleeName())) {
          containsFutureCache[node] = true;
          return true;
        }
        bool found = llvm::any_of(getChildren(node), containsFuture);
        containsFutureCache[node] = found;
        return found;
      };
      DenseSet<Operation *> capturedExpressions;
      std::function<LogicalResult(Operation *)> captureCurrentFragments =
          [&](Operation *node) -> LogicalResult {
        if (auto call = dyn_cast<semantic::SVCallExpressionOp>(node);
            call && isGlobalFutureSampledFunction(call.getCalleeName()))
          return success();
        if (!containsFuture(node)) {
          if (!capturedExpressions.insert(node).second)
            return success();
          FailureOr<Value> value = unit.lowerExpression(node);
          if (failed(value))
            return failure();
          expressionCaptures.emplace_back(node, *value);
          return success();
        }
        for (Operation *child : getChildren(node))
          if (failed(captureCurrentFragments(child)))
            return failure();
        return success();
      };
      for (Operation *root : predicateRoots)
        if (failed(captureCurrentFragments(root)))
          return failure();

      for (semantic::SVCallExpressionOp call : globalFutureCalls) {
        if (call.getCalleeName() == "$future_gclk")
          continue;
        SmallVector<Operation *> arguments = getChildren(call);
        if (call.getArgumentCount() != 1 || arguments.size() != 1)
          return call.emitError("requires exactly one argument"), failure();
        FailureOr<Value> currentValue = unit.lowerSampledValue(
            arguments.front(), getSemanticLocation(call));
        if (failed(currentValue))
          return failure();
        futureCurrentCaptures.emplace_back(call.getOperation(), *currentValue);
      }
    }

    if (failed(spawnResolver(expressionCaptures, futureCurrentCaptures)))
      return failure();
    cf::BranchOp::create(builder, location, newAttempt ? newAttempt : wait);
    if (pending) {
      unit.setCurrent(newAttempt);
      ensureAttemptEnabled(attemptEnabled);
      if (attemptEnabled) {
        Block *enabled = unit.addBlock();
        cf::CondBranchOp::create(builder, location, attemptEnabled, enabled,
                                 ValueRange{}, wait, ValueRange{});
        unit.setCurrent(enabled);
      }
      FailureOr<Value> antecedent;
      {
        llvm::SaveAndRestore<bool> sampled(sampleAssertionValues, true);
        llvm::SaveAndRestore<Operation *> sampledClock(activeSampledClock,
                                                       clock);
        antecedent = evaluateGlobalFutureBoolean(
            builder, location, futurePlan->antecedent,
            [&](Operation *predicate) -> FailureOr<Value> {
              FailureOr<Value> value = unit.lowerExpression(predicate);
              if (failed(value))
                return failure();
              return unit.truthValue(*value, getSemanticLocation(predicate));
            },
            [&](const FixedSequenceAge::CaseGuard &guard) -> FailureOr<Value> {
              FailureOr<Value> selector = unit.lowerExpression(guard.selector);
              if (failed(selector))
                return failure();
              return unit.lowerCaseLabel(*selector, selector->getType(),
                                         guard.selector, guard.label,
                                         semantic::SVCaseCondition::Normal);
            });
      }
      if (failed(antecedent))
        return failure();
      sim::SimRefStoreOp::create(builder, location, *antecedent, pending);
      if (op.getHasPassAction() || cov::has<cov::AssertionPointIndex>(op)) {
        Block *vacuous = unit.addBlock();
        cf::CondBranchOp::create(builder, location, *antecedent, wait,
                                 ValueRange{}, vacuous, ValueRange{});
        unit.setCurrent(vacuous);
        Value marker = arith::ConstantIntOp::create(builder, location, 1, 1);
        if (failed(
                spawnResolver({}, {}, {{globalFutureVacuousCapture, marker}})))
          return failure();
      }
      cf::BranchOp::create(builder, location, wait);
    }
    sim::mark<sim::metadata::GlobalFutureMonitor>(function);
    return success();
  }

  if (auto candidate =
          dyn_cast_or_null<semantic::SVAbortAssertionExprOp>(property)) {
    SmallVector<Operation *> nested = getChildren(candidate);
    if (nested.size() != 2)
      return candidate.emitError("malformed property abort expression"),
             failure();
    abort = candidate;
    abortCondition = nested.front();
    property = unwrapAssertionInstance(nested.back());
    if (!property)
      return candidate.emitError(
                 "property abort wraps an unsupported assertion instance"),
             failure();
  }

  if (auto candidate =
          dyn_cast_or_null<semantic::SVUnaryAssertionExprOp>(property);
      candidate &&
      candidate.getOperatorKind() == semantic::SVAssertionUnaryOperator::Not) {
    SmallVector<Operation *> nested = getChildren(candidate);
    if (candidate.getHasRange() || nested.size() != 1)
      return candidate.emitError("malformed property negation"), failure();
    Operation *operand = unwrapAssertionInstance(nested.front());
    semantic::SVAbortAssertionExprOp negatedAbort;
    Operation *negatedAbortCondition = nullptr;
    if (!abort && operand) {
      if (auto nestedAbort =
              dyn_cast<semantic::SVAbortAssertionExprOp>(operand)) {
        SmallVector<Operation *> abortChildren = getChildren(nestedAbort);
        if (abortChildren.size() != 2)
          return nestedAbort.emitError("malformed property abort expression"),
                 failure();
        Operation *abortOperand = unwrapAssertionInstance(abortChildren.back());
        if (!abortOperand)
          return nestedAbort.emitError(
                     "property abort wraps an unsupported assertion instance"),
                 failure();
        negatedAbort = nestedAbort;
        negatedAbortCondition = abortChildren.front();
        operand = abortOperand;
      }
    }
    Operation *fixedOperand = operand;
    bool explicitStrength = false;
    if (auto strength =
            dyn_cast_or_null<semantic::SVStrongWeakAssertionExprOp>(operand)) {
      explicitStrength = true;
      SmallVector<Operation *> strengthChildren = getChildren(strength);
      if (strengthChildren.size() != 1)
        return strength.emitError("malformed strong/weak property"), failure();
      fixedOperand = unwrapAssertionInstance(strengthChildren.front());
    }
    // Keep unqualified one-cycle Boolean negation on the DNF path, where the
    // optional compiler-side solver can minimize the complemented formula.
    // Temporal negation retains the deterministic, branching, implication,
    // or aggregate persistent operand monitor and flips its one property
    // result at the exact clock where that result becomes known.
    if (fixedOperand) {
      bool temporal = false;
      if (auto binary =
              dyn_cast<semantic::SVBinaryAssertionExprOp>(fixedOperand))
        temporal =
            binary.getOperatorKind() ==
                semantic::SVAssertionBinaryOperator::OverlappedImplication ||
            binary.getOperatorKind() ==
                semantic::SVAssertionBinaryOperator::NonOverlappedImplication ||
            binary.getOperatorKind() ==
                semantic::SVAssertionBinaryOperator::OverlappedFollowedBy ||
            binary.getOperatorKind() ==
                semantic::SVAssertionBinaryOperator::NonOverlappedFollowedBy;
      if (!temporal) {
        FailureOr<FixedSequenceAlternatives> fixed =
            compileFixedSequenceAlternatives(fixedOperand, clock);
        bool valid = succeeded(fixed) && !fixed->empty() &&
                     llvm::all_of(*fixed, [](const FixedSequence &alternative) {
                       return !alternative.emptyMatch &&
                              !alternative.vacuousSuccess &&
                              !alternative.ages.empty();
                     });
        temporal = valid &&
                   (negatedAbort || explicitStrength ||
                    llvm::any_of(*fixed, [](const FixedSequence &alternative) {
                      return alternative.ages.size() > 1;
                    }));
      }
      if (!temporal)
        temporal = succeeded(compilePersistentDelay(fixedOperand)) ||
                   succeeded(compilePersistentUnary(fixedOperand)) ||
                   succeeded(compilePersistentUntil(fixedOperand)) ||
                   succeeded(compilePersistentRepetition(fixedOperand));
      if (temporal) {
        temporalNegation = candidate;
        property = operand;
        if (negatedAbort) {
          abort = negatedAbort;
          abortCondition = negatedAbortCondition;
          temporalNegationOutsideAbort = true;
          sim::mark<sim::metadata::TemporalPropertyNegationOutsideAbort>(
              function);
        }
        sim::mark<sim::metadata::TemporalPropertyNegation>(function);
      }
    }
  }

  semantic::SVStrongWeakAssertionExprOp consequentEndStrength;
  if (auto candidate =
          dyn_cast_or_null<semantic::SVStrongWeakAssertionExprOp>(property)) {
    SmallVector<Operation *> nested = getChildren(candidate);
    if (nested.size() != 1)
      return candidate.emitError("malformed strong/weak property"), failure();
    endStrength = candidate;
    property = unwrapAssertionInstance(nested.front());
    if (!property)
      return candidate.emitError(
                 "strong/weak wraps an unsupported assertion instance"),
             failure();
  }
  endStrengthSource =
      endStrength
          ? endStrength.getOperation()
          : (temporalNegation ? temporalNegation.getOperation() : nullptr);

  Operation *outerFirstMatchOperation = nullptr;
  Operation *outerFirstMatchSequence = nullptr;
  if (auto first = dyn_cast<semantic::SVFirstMatchAssertionExprOp>(property)) {
    SmallVector<Operation *> nested = getChildren(first);
    if (first.getMatchItemCount() != 0 || nested.size() != 1)
      return emitError(getSemanticLocation(first))
                 << "bounded first_match does not yet support match items",
             failure();
    firstMatch = true;
    outerFirstMatchOperation = first.getOperation();
    outerFirstMatchSequence = unwrapAssertionInstance(nested.front());
    if (!outerFirstMatchSequence)
      return first.emitError(
                 "first_match wraps an unsupported assertion instance"),
             failure();
  }
  auto hasOnlyFirstMatchBoundary = [](const FixedSequence &candidate,
                                      Operation *firstMatchOperation) {
    if (!firstMatchOperation || candidate.firstMatchBoundaries.size() != 1 ||
        candidate.ages.empty())
      return false;
    const FirstMatchBoundary &boundary = candidate.firstMatchBoundaries.front();
    return boundary.age + 1 == candidate.ages.size() &&
           boundary.groupPath.size() == 1 &&
           boundary.groupPath.front().operation == firstMatchOperation &&
           boundary.groupPath.front().activation == 0;
  };
  auto hasOnlyOuterFirstMatchBoundary = [&](const FixedSequence &candidate) {
    return firstMatch &&
           hasOnlyFirstMatchBoundary(candidate, outerFirstMatchOperation);
  };

  FailureOr<MultiClockSequence> compiledMultiClock =
      compileMultiClockSequence(property, clock);
  if (succeeded(compiledMultiClock) && compiledMultiClock->changesClock &&
      !compiledMultiClock->hasLeadingDelay &&
      (compiledMultiClock->stages.empty() ||
       !areEquivalentDirectClocks(clock,
                                  compiledMultiClock->stages.front().clock)))
    return emitError(getSemanticLocation(property))
               << "immediate cross-clock sequence terms require an age-zero "
                  "term on the source clock before a ##1 handoff",
           failure();
  if (succeeded(compiledMultiClock) && compiledMultiClock->changesClock) {
    multiClockSequence = std::move(*compiledMultiClock);
    if (disable || expectMonitor || firstMatch || actionControlled ||
        op.getAssertionKind() == semantic::SVAssertionKind::CoverSequence)
      return emitError(getSemanticLocation(property))
                 << "multi-clock sequence handoff currently requires a plain "
                    "property directive without disable iff, "
                    "action control, expect, or cover-sequence per-match "
                    "accounting",
             failure();
    if (localMonitor &&
        llvm::any_of(multiClockSequence.stages,
                     [](const MultiClockSequenceStage &stage) {
                       return llvm::any_of(
                           stage.matchItems, [](Operation *item) {
                             return isa<semantic::SVCallExpressionOp>(item);
                           });
                     }))
      return emitError(getSemanticLocation(property))
                 << "multiclocked local flow does not support match-item "
                    "subroutine calls",
             failure();
    if (localMonitor && multiClockSequence.terminalConjunction)
      return emitError(getSemanticLocation(property))
                 << "a multiclocked conjunction does not yet support "
                    "branch-local assertion variables",
             failure();
    for (const MultiClockSequenceStage &stage : multiClockSequence.stages) {
      if (!isDirectClock(stage.clock))
        return emitError(getSemanticLocation(stage.clock))
                   << "multi-clock sequence stages require one direct "
                      "addressable edge clock with at most one direct iff",
               failure();
    }

    multiClockAttempt = true;
  }

  bool consequentAlternativesAdmissionEligible = true;
  bool consequentEndStrengthComposable = true;
  Operation *directFirstMatchConsequent = nullptr;
  Operation *directFirstMatchConsequentSequence = nullptr;
  Operation *consequentFirstMatchOperation = nullptr;
  bool erasedConsequentFirstMatch = false;
  auto recordBooleanMinimization = [&](const BooleanMinimizationStats &stats,
                                       sim::BooleanMinimizationScope scope) {
    SmallVector<Attribute> records;
    if (ArrayAttr existing =
            sim::get<sim::metadata::BooleanMinimizations>(function))
      llvm::append_range(records, existing);
    records.push_back(sim::BooleanMinimizationAttr::get(
        builder.getContext(), scope, stats.backend, stats.solverQueries,
        stats.alternativesBefore, stats.alternativesAfter, stats.literalsBefore,
        stats.literalsAfter));
    sim::set<sim::metadata::BooleanMinimizations>(
        function, builder.getArrayAttr(records));
  };
  if (multiClockAttempt) {
    // The staged actor below owns temporal evaluation. Keep the ordinary
    // validation path structurally nonempty without constructing bitset
    // monitor state that it will never use.
    sequence.ages.resize(1);
  } else if (auto binary =
                 dyn_cast_or_null<semantic::SVBinaryAssertionExprOp>(property);
             binary &&
             (binary.getOperatorKind() ==
                  semantic::SVAssertionBinaryOperator::OverlappedImplication ||
              binary.getOperatorKind() == semantic::SVAssertionBinaryOperator::
                                              NonOverlappedImplication ||
              binary.getOperatorKind() ==
                  semantic::SVAssertionBinaryOperator::OverlappedFollowedBy ||
              binary.getOperatorKind() == semantic::SVAssertionBinaryOperator::
                                              NonOverlappedFollowedBy)) {
    SmallVector<Operation *> operands = getChildren(binary);
    if (operands.size() != 2)
      return binary.emitError("malformed implication/followed-by property"),
             failure();
    nonoverlapped =
        binary.getOperatorKind() ==
            semantic::SVAssertionBinaryOperator::NonOverlappedImplication ||
        binary.getOperatorKind() ==
            semantic::SVAssertionBinaryOperator::NonOverlappedFollowedBy;
    followedBy =
        binary.getOperatorKind() ==
            semantic::SVAssertionBinaryOperator::OverlappedFollowedBy ||
        binary.getOperatorKind() ==
            semantic::SVAssertionBinaryOperator::NonOverlappedFollowedBy;
    Operation *rhsOperand = operands.back();
    // IEEE 1800-2023 16.12.7 and 16.12.9: a consequent that is itself an
    // implication (followed-by under followed-by) fuses into the antecedent.
    // s1 |-> (s2 |-> p) is (s1 ##0 s2) |-> p and s1 |=> (s2 |-> p) is
    // (s1 ##1 s2) |-> p; the innermost operator decides the final handoff.
    SmallVector<std::pair<Operation *, uint64_t>, 2> fusedAntecedents;
    while (auto inner = dyn_cast_or_null<semantic::SVBinaryAssertionExprOp>(
               unwrapAssertionInstance(rhsOperand))) {
      semantic::SVAssertionBinaryOperator kind = inner.getOperatorKind();
      bool innerFollowedBy =
          kind == semantic::SVAssertionBinaryOperator::OverlappedFollowedBy ||
          kind == semantic::SVAssertionBinaryOperator::NonOverlappedFollowedBy;
      bool innerImplication =
          kind == semantic::SVAssertionBinaryOperator::OverlappedImplication ||
          kind == semantic::SVAssertionBinaryOperator::NonOverlappedImplication;
      SmallVector<Operation *> innerOperands = getChildren(inner);
      if ((followedBy ? !innerFollowedBy : !innerImplication) ||
          innerOperands.size() != 2)
        break;
      fusedAntecedents.push_back(
          {innerOperands.front(), nonoverlapped ? 1 : 0});
      nonoverlapped =
          kind ==
              semantic::SVAssertionBinaryOperator::NonOverlappedImplication ||
          kind == semantic::SVAssertionBinaryOperator::NonOverlappedFollowedBy;
      rhsOperand = innerOperands.back();
    }
    Operation *consequentOperand = rhsOperand;
    if (auto strength =
            dyn_cast<semantic::SVStrongWeakAssertionExprOp>(rhsOperand)) {
      SmallVector<Operation *> strengthChildren = getChildren(strength);
      if (strengthChildren.size() != 1)
        return strength.emitError("malformed strong/weak consequent"),
               failure();
      consequentEndStrength = strength;
      explicitConsequentEndStrong =
          strength.getStrength() == semantic::SVAssertionStrength::Strong;
      rhsOperand = unwrapAssertionInstance(strengthChildren.front());
      if (!rhsOperand)
        return strength.emitError(
                   "strong/weak consequent wraps an unsupported assertion "
                   "instance"),
               failure();
    }
    if (Operation *executableRhs = unwrapAssertionInstance(rhsOperand)) {
      if (auto first =
              dyn_cast<semantic::SVFirstMatchAssertionExprOp>(executableRhs)) {
        SmallVector<Operation *> firstChildren = getChildren(first);
        if (first.getMatchItemCount() == 0 && firstChildren.size() == 1) {
          Operation *sequence = unwrapAssertionInstance(firstChildren.front());
          if (sequence) {
            directFirstMatchConsequent = executableRhs;
            directFirstMatchConsequentSequence = sequence;
            consequentFirstMatchOperation = first.getOperation();
          }
        }
      }
    }
    FailureOr<FixedSequenceAlternatives> lhs =
        compileFixedSequenceAlternatives(operands.front(), clock);
    for (auto [operand, delay] : fusedAntecedents) {
      FailureOr<FixedSequenceAlternatives> inner =
          compileFixedSequenceAlternatives(operand, clock);
      // An inner antecedent's empty match has no endpoint under |-> and starts
      // its consequent on the current tick under |=>, which concatenation
      // does not express; such antecedents stay unfused.
      if (failed(lhs) || failed(inner) || inner->empty() ||
          llvm::any_of(*inner,
                       [](const FixedSequence &alternative) {
                         return alternative.emptyMatch;
                       }) ||
          lhs->size() > maxFixedSequenceAlternatives / inner->size()) {
        lhs = failure();
        break;
      }
      FixedSequenceAlternatives fused;
      bool fusible = true;
      for (const FixedSequence &prefix : *lhs)
        for (const FixedSequence &suffix : *inner) {
          FixedSequence combined = prefix;
          fusible &= succeeded(appendFixedSequence(combined, suffix, delay));
          fused.push_back(std::move(combined));
        }
      if (!fusible) {
        lhs = failure();
        break;
      }
      lhs = std::move(fused);
    }
    FailureOr<FixedSequenceAlternatives> rhs = compileFixedSequenceAlternatives(
        directFirstMatchConsequent ? directFirstMatchConsequent : rhsOperand,
        clock);
    FailureOr<PersistentDelaySequence> delayedRhs = compilePersistentDelay(
        directFirstMatchConsequentSequence ? directFirstMatchConsequentSequence
                                           : rhsOperand);
    FailureOr<PersistentUnaryProperty> unaryRhs =
        compilePersistentUnary(rhsOperand);
    FailureOr<PersistentUntilProperty> untilRhs =
        compilePersistentUntil(rhsOperand);
    FailureOr<PersistentRepetitionSequence> repetitionRhs =
        compilePersistentRepetition(directFirstMatchConsequentSequence
                                        ? directFirstMatchConsequentSequence
                                        : rhsOperand);
    FailureOr<PersistentRepetitionSequence> repetitionLhs =
        fusedAntecedents.empty() ? compilePersistentRepetition(operands.front())
                                 : FailureOr<PersistentRepetitionSequence>();
    if (succeeded(repetitionLhs)) {
      if (followedBy)
        return emitError(getSemanticLocation(operands.front()))
                   << "persistent repetition antecedents do not yet compose "
                      "with followed-by",
               failure();
      bool oneCycleBooleanConsequent =
          succeeded(rhs) && rhs->size() == 1 &&
          isSingleBooleanAge(rhs->front()) && !rhs->front().vacuousSuccess &&
          !rhs->front().hasIntrinsicEndStrength &&
          rhs->front().firstMatchBoundaries.empty();
      if (!oneCycleBooleanConsequent || consequentEndStrength ||
          directFirstMatchConsequent)
        return emitError(getSemanticLocation(consequentOperand))
                   << "persistent implication antecedents "
                      "currently require one nonvacuous one-cycle Boolean "
                      "consequent without strength, first_match, or match "
                      "items",
               failure();
      FixedSequence alwaysMatches;
      alwaysMatches.ages.resize(1);
      lhs = FixedSequenceAlternatives{std::move(alwaysMatches)};
      repetitionRhs = std::move(*repetitionLhs);
      persistentAntecedentConsequent = rhs->front().ages.front();
      persistentAntecedentImplication = true;
    }
    if (succeeded(lhs)) {
      bool hasEmpty = llvm::any_of(
          *lhs, [](const FixedSequence &value) { return value.emptyMatch; });
      if (hasEmpty && nonoverlapped) {
        bool allEmpty = llvm::all_of(
            *lhs, [](const FixedSequence &value) { return value.emptyMatch; });
        // An empty nonoverlapped match starts its consequent at the nearest
        // clock tick beginning with the antecedent start. In this singly
        // clocked monitor that is the current tick. Represent each empty match
        // as a predicate-free one-age activation. For an empty-only antecedent
        // the ordinary deterministic path can suppress the global handoff. A
        // mixed antecedent keeps that handoff for its nonempty endpoints and
        // marks the empty channel for current-tick dispatch by the source-age
        // coalescer.
        for (FixedSequence &value : *lhs) {
          if (!value.emptyMatch)
            continue;
          value = FixedSequence{};
          value.ages.resize(1);
          value.currentTickConsequentStart = !allEmpty;
        }
        if (allEmpty) {
          nonoverlapped = false;
          sim::mark<sim::metadata::EmptyAntecedentNonoverlap>(function);
        } else {
          sim::mark<sim::metadata::MixedEmptyAntecedentNonoverlap>(function);
        }
      } else if (hasEmpty) {
        // Empty matches have no endpoint and therefore do not trigger an
        // overlapped consequent. A mixed antecedent remains nondegenerate by
        // virtue of its retained nonempty alternatives.
        llvm::erase_if(
            *lhs, [](const FixedSequence &value) { return value.emptyMatch; });
        sim::mark<sim::metadata::OverlappedEmptyMatchesIgnored>(function);
        if (lhs->empty())
          return emitError(getSemanticLocation(operands.front()))
                     << "an overlapping implication/followed-by antecedent "
                        "must admit a nonempty match",
                 failure();
      }
    }
    if (succeeded(rhs) && llvm::any_of(*rhs, [](const FixedSequence &value) {
          return value.emptyMatch;
        }))
      return emitError(getSemanticLocation(consequentOperand))
                 << "an empty-match sequence cannot be used as an "
                    "implication/followed-by consequent property",
             failure();
    if (failed(lhs) || lhs->empty() ||
        llvm::any_of(*lhs, [](const FixedSequence &value) {
          return value.ages.empty();
        })) {
      if (diagnoseUnsupportedConcurrentFeature(operands.front(),
                                               /*nested=*/true))
        return failure();
      return binary.emitError(
                 "AOT implication/followed-by antecedent must expand to at "
                 "most 256 bounded alternatives within the 63-cycle "
                 "horizon"),
             failure();
    }
    if ((failed(rhs) || rhs->empty() ||
         llvm::any_of(
             *rhs,
             [](const FixedSequence &value) { return value.ages.empty(); })) &&
        failed(delayedRhs) && failed(unaryRhs) && failed(untilRhs) &&
        failed(repetitionRhs)) {
      if (diagnoseUnsupportedConcurrentFeature(consequentOperand,
                                               /*nested=*/true))
        return failure();
      return binary.emitError(
                 "AOT implication/followed-by consequent must expand to at "
                 "most 256 bounded alternatives within the 63-cycle "
                 "horizon"),
             failure();
    }
    antecedentAlternativeAdmissionCount = lhs->size();
    if ((succeeded(delayedRhs) || succeeded(repetitionRhs)) &&
        directFirstMatchConsequentSequence) {
      erasedConsequentFirstMatch = true;
      sim::mark<sim::metadata::ConsequentFirstMatchEquivalence>(function);
    }
    if (succeeded(rhs)) {
      // When both sides branch, an outer consequent first_match wraps a
      // sequence used directly as a property. IEEE 16.12.2 makes both its
      // strong and weak truth identical to the unwrapped sequence. With match
      // items already excluded, the property result has no observable
      // endpoint multiplicity, so erase exactly this outer priority boundary.
      // Nested boundaries remain attached and retain the existing rejection.
      if (lhs->size() > 1 && rhs->size() > 1 && consequentFirstMatchOperation &&
          llvm::all_of(*rhs, [&](const FixedSequence &alternative) {
            return hasOnlyFirstMatchBoundary(alternative,
                                             consequentFirstMatchOperation);
          })) {
        for (FixedSequence &alternative : *rhs)
          alternative.firstMatchBoundaries.clear();
        erasedConsequentFirstMatch = true;
        sim::mark<sim::metadata::ConsequentFirstMatchEquivalence>(function);
      }
      if (consequentEndStrength) {
        for (FixedSequence &alternative : *rhs) {
          alternative.intrinsicEndStrong = *explicitConsequentEndStrong;
          alternative.hasIntrinsicEndStrength = true;
        }
      }
      consequentAlternativeAdmissionCount = rhs->size();
      consequentAlternativesAdmissionEligible =
          llvm::all_of(*rhs, [](const FixedSequence &alternative) {
            return !alternative.ages.empty() && !alternative.vacuousSuccess &&
                   alternative.firstMatchBoundaries.empty() &&
                   llvm::all_of(alternative.ages,
                                [](const FixedSequenceAge &age) {
                                  return age.matchItems.empty();
                                });
          });
      bool hasIntrinsicEndStrength =
          llvm::any_of(*rhs, [](const FixedSequence &alternative) {
            return alternative.hasIntrinsicEndStrength;
          });
      if (hasIntrinsicEndStrength) {
        if (explicitConsequentEndStrong)
          consequentUniformIntrinsicEndStrong = explicitConsequentEndStrong;
        else
          consequentUniformIntrinsicEndStrong =
              analyzeUniformIntrinsicEndStrength(consequentOperand, clock);
        consequentEndStrengthComposable =
            consequentUniformIntrinsicEndStrong.has_value();
      }
    }
    // Once branching antecedent results are coalesced by source attempt,
    // equivalent same-endpoint alternatives are idempotent for both universal
    // implication and existential followed-by evaluation.  Minimize both
    // sides before materializing monitor channels. Cover sequence alone must
    // retain source match multiplicity. The raw admission counts above still
    // enforce the pre-minimization expansion cap.
    if (!coverSequence)
      if (std::optional<BooleanMinimizationStats> stats =
              minimizeBooleanAlternatives(*lhs))
        recordBooleanMinimization(*stats,
                                  sim::BooleanMinimizationScope::Antecedent);
    if (!coverSequence && succeeded(rhs))
      if (std::optional<BooleanMinimizationStats> stats =
              minimizeBooleanAlternatives(*rhs))
        recordBooleanMinimization(*stats,
                                  sim::BooleanMinimizationScope::Consequent);
    implication = binary;
    bool ordinaryBranchingConsequentAfterMinimization =
        lhs->front().ages.size() == 1 && succeeded(rhs) && rhs->size() > 1;
    bool sourceAttemptCanRemainPending =
        lhs->front().ages.size() > 1 ||
        (succeeded(rhs) &&
         (nonoverlapped ||
          llvm::any_of(*rhs, [](const FixedSequence &alternative) {
            return alternative.ages.size() > 1;
          })));
    // An expect statement or a procedural attempt evaluates exactly one
    // attempt, so it walks one deterministic antecedent directly instead of
    // coalescing source ages.
    bool useSourceAgeCoalescer =
        lhs->size() == 1 && sourceAttemptCanRemainPending &&
        (antecedentAlternativeAdmissionCount > 1 ||
         lhs->front().ages.size() > 1) &&
        !localMonitor && !expectMonitor && !proceduralAttempt &&
        !ordinaryBranchingConsequentAfterMinimization;
    if (lhs->size() == 1 && !useSourceAgeCoalescer)
      antecedentSequence = std::move(lhs->front());
    else
      antecedentAlternatives = std::move(*lhs);
    if (succeeded(delayedRhs)) {
      persistentDelay = std::move(*delayedRhs);
      hasPersistentDelay = true;
      // The compact implication path below feeds each antecedent match into
      // the deterministic bounded-prefix pipeline. Prefix attempts remain
      // one bit per age because at most one new antecedent match starts on a
      // clock tick; successful prefixes then merge into the delay aggregate.
      sequence.ages.resize(1);
    } else if (succeeded(unaryRhs)) {
      persistentUnary = std::move(*unaryRhs);
      hasPersistentUnary = true;
      sequence.ages.resize(1);
    } else if (succeeded(untilRhs)) {
      persistentUntil = std::move(*untilRhs);
      hasPersistentUntil = true;
      sequence.ages.resize(1);
    } else if (succeeded(repetitionRhs)) {
      persistentRepetition = std::move(*repetitionRhs);
      hasPersistentRepetition = true;
      sequence.ages.resize(1);
    } else {
      if (rhs->size() == 1)
        sequence = std::move(rhs->front());
      else
        consequentAlternatives = std::move(*rhs);
    }
    if (followedBy)
      sim::mark<sim::metadata::FollowedByMonitor>(function);
  } else {
    if (FailureOr<PersistentDelaySequence> delay = compilePersistentDelay(
            outerFirstMatchSequence ? outerFirstMatchSequence : property);
        succeeded(delay)) {
      persistentDelay = std::move(*delay);
      hasPersistentDelay = true;
      if (outerFirstMatchSequence)
        sim::mark<sim::metadata::PersistentFirstMatchEquivalence>(function);
      sequence.ages.resize(1);
    } else if (FailureOr<PersistentUnaryProperty> unary =
                   compilePersistentUnary(property);
               succeeded(unary)) {
      persistentUnary = std::move(*unary);
      hasPersistentUnary = true;
      // The aggregate monitor owns its warm-up and eligible token counts.
      // Keep ordinary bounded validation structurally nonempty.
      sequence.ages.resize(1);
    } else if (FailureOr<PersistentUntilProperty> until =
                   compilePersistentUntil(property);
               succeeded(until)) {
      persistentUntil = std::move(*until);
      hasPersistentUntil = true;
      // The persistent monitor owns one aggregate live-attempt counter below.
      // Keep ordinary bounded validation structurally nonempty.
      sequence.ages.resize(1);
    } else if (FailureOr<PersistentRepetitionSequence> persistent =
                   compilePersistentRepetition(outerFirstMatchSequence
                                                   ? outerFirstMatchSequence
                                                   : property);
               succeeded(persistent)) {
      persistentRepetition = std::move(*persistent);
      hasPersistentRepetition = true;
      if (outerFirstMatchSequence)
        sim::mark<sim::metadata::PersistentFirstMatchEquivalence>(function);
      // The persistent monitor owns its own token state below. Keep ordinary
      // bounded validation structurally nonempty without allocating the fixed
      // age bitset.
      sequence.ages.resize(1);
    } else {
      FailureOr<FixedSequenceAlternatives> compiled =
          compileFixedSequenceAlternatives(property, clock);
      if (failed(compiled) || compiled->empty()) {
        if (!localMonitor && !expectMonitor && !proceduralAttempt &&
            !actionControlled && !coverSequence && !firstMatch && !abort)
          windowSequence = compileFiniteSequenceWindows(property);
        if (windowSequence) {
          sequence.ages.resize(1);
        } else {
          if (diagnoseUnsupportedConcurrentFeature(property))
            return failure();
          return emitError(getSemanticLocation(property))
                     << "bounded AOT sequence compilation failed: the property "
                        "either exceeds the 63-cycle or 256-alternative limit, "
                        "or combines bounded operators in a form whose "
                        "endpoint ordering is not executable yet",
                 failure();
        }
      } else {
        if (llvm::any_of(*compiled, [](const FixedSequence &alternative) {
              return alternative.emptyMatch;
            }))
          return emitError(getSemanticLocation(property))
                     << (coverSequence
                             ? "standalone empty-match cover-sequence "
                               "accounting is not executable yet"
                             : "a sequence used as a property cannot admit an "
                               "empty match")
                     << "; use positive-delay concatenation to eliminate the "
                        "empty match",
                 failure();
        // IEEE 16.12.2 makes strong/weak sequence truth insensitive to an outer
        // first_match. Expect uses strong(sequence) by default and also admits
        // explicit strong/weak, so erase exactly that outer boundary before
        // minimization. Retain any nested boundary for rejection below.
        if (expectMonitor && firstMatch &&
            llvm::all_of(*compiled, hasOnlyOuterFirstMatchBoundary))
          for (FixedSequence &alternative : *compiled)
            alternative.firstMatchBoundaries.clear();
        if (!coverSequence) {
          if (std::optional<BooleanMinimizationStats> stats =
                  minimizeBooleanAlternatives(*compiled))
            recordBooleanMinimization(*stats,
                                      sim::BooleanMinimizationScope::Property);
        }
        if (compiled->size() == 1)
          sequence = std::move(compiled->front());
        else
          sequenceAlternatives = std::move(*compiled);
      }
    }
  }
  if (consequentEndStrength) {
    if (!endStrengthSource)
      endStrengthSource = consequentEndStrength.getOperation();
    sim::set<sim::metadata::ConsequentEndOfSimulationStrength>(
        function, builder.getStringAttr(semantic::stringifySVAssertionStrength(
                      consequentEndStrength.getStrength())));
  }
  sequenceCompletionSource = property;
  if (endStrength)
    sequenceCompletionSource = endStrength.getOperation();
  if (consequentEndStrength)
    sequenceCompletionSource = consequentEndStrength.getOperation();
  branchingSequence = !sequenceAlternatives.empty();
  branchingAntecedent = !antecedentAlternatives.empty();
  branchingConsequent = !consequentAlternatives.empty();
  auto isOneCycleExpectSequence = [](const FixedSequence &candidate) {
    return candidate.ages.size() == 1 &&
           candidate.firstMatchBoundaries.empty() &&
           candidate.ages.front().matchItems.empty();
  };
  auto isBoundedBranchingExpectSequence = [](const FixedSequence &candidate) {
    return !candidate.ages.empty() && candidate.firstMatchBoundaries.empty() &&
           llvm::all_of(candidate.ages, [](const FixedSequenceAge &age) {
             return age.matchItems.empty();
           });
  };
  expectOneCycleBoolean =
      expectMonitor && !implication &&
      (branchingSequence
           ? llvm::all_of(sequenceAlternatives, isOneCycleExpectSequence)
           : isOneCycleExpectSequence(sequence));
  expectBoundedBranching =
      expectMonitor && branchingSequence &&
      llvm::all_of(sequenceAlternatives, isBoundedBranchingExpectSequence);
  bool expectHasIntrinsicEndStrength =
      expectMonitor && !implication &&
      (sequence.hasIntrinsicEndStrength ||
       llvm::any_of(sequenceAlternatives, [](const FixedSequence &alternative) {
         return alternative.hasIntrinsicEndStrength;
       }));
  if (expectMonitor && endStrength) {
    expectEndStrong =
        endStrength.getStrength() == semantic::SVAssertionStrength::Strong;
  } else if (expectHasIntrinsicEndStrength) {
    expectEndStrong = analyzeUniformIntrinsicEndStrength(property, clock);
    if (!expectEndStrong)
      return emitError(getSemanticLocation(property))
                 << "expect over bounded temporal property operators "
                    "currently requires one uniform weak or strong completion "
                    "rule composed from direct operators; mixed or "
                    "phase-sensitive intrinsic strength requires per-progress "
                    "end-of-simulation state",
             failure();
  }
  deterministicImplicationNeedsEOS =
      implication && !branchingAntecedent && !branchingConsequent &&
      !hasPersistentDelay && !hasPersistentUnary && !hasPersistentUntil &&
      !hasPersistentRepetition &&
      (antecedentSequence.ages.size() > 1 || nonoverlapped ||
       sequence.ages.size() > 1);
  bool branchingConsequentHasIntrinsicEndStrength = llvm::any_of(
      consequentAlternatives, [](const FixedSequence &alternative) {
        return alternative.hasIntrinsicEndStrength;
      });
  bool rawCombinedBranching = antecedentAlternativeAdmissionCount > 1 &&
                              consequentAlternativeAdmissionCount > 1;
  bool rawCombinedBranchingWithinLimit =
      !rawCombinedBranching ||
      antecedentAlternativeAdmissionCount <=
          maxFixedSequenceAlternatives / consequentAlternativeAdmissionCount;
  bool combinedBranching = branchingAntecedent && branchingConsequent;
  combinedBoundedBranching =
      combinedBranching && rawCombinedBranchingWithinLimit &&
      consequentAlternativesAdmissionEligible &&
      llvm::all_of(
          consequentAlternatives, [](const FixedSequence &alternative) {
            return !alternative.ages.empty() && !alternative.vacuousSuccess &&
                   alternative.firstMatchBoundaries.empty() &&
                   llvm::all_of(alternative.ages,
                                [](const FixedSequenceAge &age) {
                                  return age.matchItems.empty();
                                });
          });
  combinedBooleanBranching = combinedBoundedBranching &&
                             llvm::all_of(consequentAlternatives,
                                          [](const FixedSequence &alternative) {
                                            return alternative.ages.size() == 1;
                                          });
  bool boundedFirstMatch =
      firstMatch || erasedConsequentFirstMatch ||
      llvm::any_of(sequenceAlternatives,
                   [](const FixedSequence &alternative) {
                     return !alternative.firstMatchBoundaries.empty();
                   }) ||
      llvm::any_of(antecedentAlternatives,
                   [](const FixedSequence &alternative) {
                     return !alternative.firstMatchBoundaries.empty();
                   }) ||
      llvm::any_of(consequentAlternatives,
                   [](const FixedSequence &alternative) {
                     return !alternative.firstMatchBoundaries.empty();
                   });
  if (boundedFirstMatch)
    sim::mark<sim::metadata::FirstMatchMonitor>(function);
  if ((!branchingSequence && !branchingConsequent && sequence.ages.empty()) ||
      llvm::any_of(sequenceAlternatives,
                   [](const FixedSequence &alternative) {
                     return alternative.ages.empty() ||
                            alternative.ages.size() > 63;
                   }) ||
      sequence.ages.size() > 63)
    return op.emitError("concurrent monitor horizon must be 1..63 cycles"),
           failure();
  antecedentHorizon = antecedentSequence.ages.size();
  for (const FixedSequence &alternative : antecedentAlternatives)
    antecedentHorizon = std::max(antecedentHorizon, alternative.ages.size());
  consequentHorizon = sequence.ages.size();
  for (const FixedSequence &alternative : sequenceAlternatives)
    consequentHorizon = std::max(consequentHorizon, alternative.ages.size());
  for (const FixedSequence &alternative : consequentAlternatives)
    consequentHorizon = std::max(consequentHorizon, alternative.ages.size());
  if (implication && antecedentHorizon + consequentHorizon > 63)
    return op.emitError(
               "combined implication/followed-by antecedent/consequent state "
               "exceeds the 63-cycle bounded monitor horizon"),
           failure();
  if (actionControlled &&
      (expectMonitor || abort || temporalNegation ||
       // IEEE 1800-2023 20.12: a local-variable monitor applies the action
       // state only to an attempt that finishes on the tick it starts.
       (localMonitor &&
        (consequentHorizon != 1 || branchingSequence || branchingAntecedent ||
         branchingConsequent)) ||
       hasPersistentDelay || hasPersistentUnary || hasPersistentUntil ||
       hasPersistentRepetition ||
       (nonoverlapped &&
        (localMonitor || branchingAntecedent || branchingConsequent)) ||
       (implication && antecedentHorizon != 1) ||
       (consequentHorizon != 1 &&
        (branchingSequence || branchingAntecedent || branchingConsequent)) ||
       (branchingAntecedent && sequence.vacuousSuccess)))
    return emitError(location)
               << "concurrent assertion action control currently requires a "
                  "fixed bounded single-clock directive without expect, "
                  "abort, multicycle locals, persistent state, branching "
                  "nonoverlapped handoff, "
                  "multicycle branching, or a vacuous branching-antecedent "
                  "consequent",
           failure();
  auto hasMatchItems = [](const FixedSequence &value) {
    return llvm::any_of(value.ages, [](const FixedSequenceAge &age) {
      return !age.matchItems.empty();
    });
  };
  if (localMonitor && branchingAntecedent) {
    auto hasMatchCall = [](const FixedSequence &candidate) {
      return llvm::any_of(candidate.ages, [](const FixedSequenceAge &age) {
        return llvm::any_of(age.matchItems, [](Operation *item) {
          return isa<semantic::SVCallExpressionOp>(item);
        });
      });
    };
    if (hasMatchCall(sequence) ||
        llvm::any_of(antecedentAlternatives, hasMatchCall))
      return emitError(getSemanticLocation(implication))
                 << "branch-local implication does not support match-item "
                    "subroutine calls",
             failure();
  }
  bool persistentConsequentImplicationEligible =
      implication && !branchingAntecedent && !branchingConsequent &&
      antecedentSequence.ages.size() == 1 &&
      !antecedentSequence.vacuousSuccess &&
      antecedentSequence.firstMatchBoundaries.empty() &&
      antecedentSequence.ages.front().matchItems.empty() &&
      antecedentSequence.ages.front().caseGuards.empty();
  if (temporalNegation && implication && !branchingAntecedent &&
      !expectMonitor &&
      (antecedentSequence.ages.size() != 1 ||
       antecedentSequence.vacuousSuccess ||
       !antecedentSequence.firstMatchBoundaries.empty() ||
       !antecedentSequence.ages.front().matchItems.empty() ||
       !antecedentSequence.ages.front().caseGuards.empty()))
    return emitError(getSemanticLocation(temporalNegation))
               << "temporal property 'not' over implication/followed-by "
                  "currently requires either a bounded antecedent handled by "
                  "the source-age coalescer or one nonvacuous Boolean or "
                  "guaranteed empty antecedent without first_match, case "
                  "guards, or match items",
           failure();
  if (implication && !localMonitor && !expectMonitor &&
      (hasMatchItems(antecedentSequence) ||
       llvm::any_of(antecedentAlternatives, hasMatchItems)))
    return emitError(getSemanticLocation(implication))
               << "implication/followed-by antecedent match items require "
                  "assertion local flow",
           failure();
  if (hasPersistentDelay && (localMonitor || expectMonitor))
    return emitError(getSemanticLocation(property))
               << "unbounded sequence delay ##[M:$] currently requires one "
                  "deterministic sequence without locals or expect; one "
                  "direct outer first_match without match items is allowed",
           failure();
  if (hasPersistentDelay && implication &&
      (branchingAntecedent || antecedentSequence.ages.size() != 1 ||
       !antecedentSequence.ages.front().matchItems.empty() ||
       !antecedentSequence.ages.front().caseGuards.empty()))
    return emitError(getSemanticLocation(implication))
               << "unbounded implication/followed-by delay currently "
                  "requires one Boolean antecedent and a deterministic "
                  "bounded consequent prefix before the final ##[M:$] "
                  "Boolean terminal",
           failure();
  if (branchingAntecedent && (expectMonitor || endStrength))
    return emitError(getSemanticLocation(implication))
               << "branching implication/followed-by antecedents currently "
                  "require a concurrent directive without expect or outer "
                  "strong/weak qualification",
           failure();
  if (branchingAntecedent && llvm::any_of(antecedentAlternatives,
                                          [](const FixedSequence &alternative) {
                                            return alternative.vacuousSuccess;
                                          }))
    return emitError(getSemanticLocation(implication))
               << "branching implication/followed-by antecedents cannot "
                  "contain vacuous property alternatives",
           failure();
  if (branchingAntecedent && !consequentEndStrengthComposable)
    return emitError(getSemanticLocation(implication))
               << "branching implication/followed-by consequents with "
                  "mixed or phase-sensitive intrinsic temporal strength "
                  "require per-progress end-of-simulation completion "
                  "metadata",
           failure();
  if ((rawCombinedBranching && !rawCombinedBranchingWithinLimit) ||
      (combinedBranching && !combinedBoundedBranching))
    return emitError(getSemanticLocation(implication))
               << "combined branching implication/followed-by currently "
                  "requires bounded consequent alternatives without "
                  "retained nested first_match boundaries, vacuous "
                  "alternatives, or match items and at most 256 "
                  "antecedent/consequent alternative pairs",
           failure();
  if (branchingConsequent &&
      ((!branchingAntecedent && antecedentSequence.ages.size() != 1) ||
       localMonitor || expectMonitor || endStrength))
    return emitError(getSemanticLocation(implication))
               << "branching implication/followed-by consequents currently "
                  "require one Boolean antecedent in a concurrent directive "
                  "without locals, expect, or outer "
                  "strong/weak qualification",
           failure();
  if (branchingConsequent &&
      llvm::any_of(consequentAlternatives, hasMatchItems))
    return emitError(getSemanticLocation(implication))
               << "branching implication/followed-by consequents do not yet "
                  "support match items or assertion-local flow",
           failure();
  if (branchingConsequent && branchingConsequentHasIntrinsicEndStrength &&
      !consequentUniformIntrinsicEndStrong)
    return emitError(getSemanticLocation(implication))
               << "branching implication/followed-by consequents with "
                  "intrinsic temporal strength require per-progress "
                  "end-of-simulation completion metadata",
           failure();
  if (deterministicImplicationNeedsEOS && sequence.hasIntrinsicEndStrength &&
      !consequentEndStrengthComposable)
    return emitError(getSemanticLocation(implication))
               << "implication/followed-by consequents with composed "
                  "intrinsic temporal strength require per-progress "
                  "end-of-simulation completion metadata",
           failure();
  if (deterministicImplicationNeedsEOS && !endStrengthSource)
    endStrengthSource = implication.getOperation();
  // A bare bounded property whose attempt is still pending when the run ends
  // completes with its strength (IEEE 1800-2023 16.12.2): weak for the
  // property of assert/assume (a sequence there is weak(sequence), F.3.4.3.1),
  // strong for cover and restrict, and the operator's own strength for
  // s_nexttime, s_always, s_eventually and their weak forms (16.12.11).
  if (!implication && !expectMonitor && !endStrengthSource &&
      !multiClockAttempt && !hasPersistentDelay && !hasPersistentUnary &&
      !hasPersistentUntil && !hasPersistentRepetition) {
    bool pendingAges = branchingSequence
                           ? llvm::any_of(sequenceAlternatives,
                                          [](const FixedSequence &alternative) {
                                            return alternative.ages.size() > 1;
                                          })
                           : sequence.ages.size() > 1;
    bool uniform = true;
    std::optional<bool> strength;
    auto note = [&](const FixedSequence &alternative) {
      if (alternative.intrinsicEndStrong.has_value()) {
        if (strength && *strength != *alternative.intrinsicEndStrong)
          uniform = false;
        strength = alternative.intrinsicEndStrong;
      } else if (alternative.hasIntrinsicEndStrength) {
        uniform = false;
      }
    };
    if (branchingSequence)
      llvm::for_each(sequenceAlternatives, note);
    else
      note(sequence);
    if (pendingAges && uniform) {
      endStrengthSource = property;
      plainEndStrong = strength;
    }
  }
  if (combinedBoundedBranching)
    // The branching-antecedent monitor owns the exact consequent truth and
    // per-antecedent match channels. Keep an ordinary placeholder state shape
    // while the source-age coalescer owns all bounded consequent alternatives.
    sequence.ages.resize(1);
  if (combinedBoundedBranching && consequentUniformIntrinsicEndStrong) {
    sequence.intrinsicEndStrong = consequentUniformIntrinsicEndStrong;
    sequence.hasIntrinsicEndStrength = true;
  }
  if (hasPersistentRepetition &&
      (localMonitor ||
       (implication && !persistentConsequentImplicationEligible) ||
       expectMonitor))
    return emitError(getSemanticLocation(property))
               << "persistent [*]/[->]/[=] repetition currently requires a "
                  "plain concurrent directive without locals; expect remains "
                  "unsupported. Implication/followed-by "
                  "additionally requires one nonvacuous Boolean or "
                  "guaranteed-empty antecedent without case guards or "
                  "first_match",
           failure();
  if (hasPersistentUntil &&
      (localMonitor ||
       (implication && !persistentConsequentImplicationEligible) ||
       expectMonitor || firstMatch || coverSequence))
    return emitError(getSemanticLocation(property))
               << "persistent until currently requires a plain assert, "
                  "assume, cover-property, or restrict directive without "
                  "locals. Implication/followed-by additionally requires one "
                  "nonvacuous Boolean or guaranteed-empty antecedent without "
                  "case guards or first_match; expect and cover-sequence "
                  "per-match accounting remain unsupported",
           failure();
  if (hasPersistentUnary &&
      (localMonitor ||
       (implication && !persistentConsequentImplicationEligible) ||
       expectMonitor || firstMatch || coverSequence))
    return emitError(getSemanticLocation(property))
               << "persistent property operator '"
               << semantic::stringifySVAssertionUnaryOperator(
                      persistentUnary.kind)
               << "' currently requires one outermost unbounded form over "
                  "a deterministic one-cycle Boolean operand without "
                  "locals or match items. Implication/followed-by additionally "
                  "requires one nonvacuous Boolean or guaranteed-empty "
                  "antecedent without case guards or first_match; expect and "
                  "cover-sequence per-match accounting remain unsupported",
           failure();
  if (abort) {
    std::string spelling =
        (Twine(abort.getIsSynchronous() ? "sync_" : "") +
         semantic::stringifySVAssertionAbortAction(abort.getAction()) + "_on")
            .str();
    bool matchItems =
        llvm::any_of(sequence.ages, [](const FixedSequenceAge &age) {
          return !age.matchItems.empty();
        });
    if (localMonitor || implication || expectMonitor || firstMatch ||
        coverSequence || branchingSequence || matchItems)
      return emitError(getSemanticLocation(abort))
                 << "SVA property operator '" << spelling
                 << "' currently requires one abort and an otherwise "
                    "deterministic bounded property or supported aggregate "
                    "persistent property, optionally with one directly "
                    "adjacent temporal property negation, without locals, "
                    "match items, "
                    "implication/followed-by, first_match, "
                    "expect, or cover-sequence per-match accounting",
             failure();
    if (abort.getIsSynchronous())
      sim::mark<sim::metadata::SynchronousPropertyAbort>(function);
    else
      sim::mark<sim::metadata::AsynchronousPropertyAbort>(function);
    sim::set<sim::metadata::PropertyAbortAction>(
        function,
        builder.getStringAttr(
            semantic::stringifySVAssertionAbortAction(abort.getAction())));
  }
  if (expectMonitor && branchingSequence && !expectBoundedBranching)
    return emitError(getSemanticLocation(property))
               << "branching expect requires at most one outer first_match "
                  "and does not support match items",
           failure();
  if (branchingSequence && (localInstance || implication))
    return emitError(getSemanticLocation(property))
               << "branching bounded sequences currently require a "
                  "concurrent directive without locals or implication",
           failure();
  if (endStrength && (implication || hasPersistentUntil || hasPersistentUnary ||
                      coverSequence))
    return emitError(getSemanticLocation(endStrengthSource))
               << "SVA '"
               << semantic::stringifySVAssertionStrength(
                      endStrength.getStrength())
               << "' end-of-simulation qualification currently requires "
                  "one outermost bounded sequence property without "
                  "implication/followed-by, unsupported persistent "
                  "operators, or cover-sequence per-match accounting",
           failure();
  if (temporalNegation && coverSequence)
    return emitError(getSemanticLocation(temporalNegation))
               << "temporal property 'not' currently requires one "
                  "deterministic or bounded branching property optionally "
                  "qualified by strong/weak, a supported aggregate "
                  "persistent property, or an implication/followed-by with "
                  "one Boolean antecedent, or a supported expect operand, "
                  "without cover-sequence per-match accounting",
           failure();
  if (branchingSequence &&
      llvm::any_of(sequenceAlternatives, [](const FixedSequence &alternative) {
        return llvm::any_of(alternative.ages, [](const FixedSequenceAge &age) {
          return !age.matchItems.empty();
        });
      }))
    return emitError(getSemanticLocation(property))
               << "branching bounded sequences do not yet support match "
                  "items",
           failure();
  if (!localMonitor && !expectMonitor && hasMatchItems(sequence))
    return emitError(getSemanticLocation(property))
               << "assertion match items require a supported local-variable "
                  "assertion instance",
           failure();

  if (expectMonitor) {
    // IEEE 1800-2023 16.17 admits any property. One attempt over a
    // deterministic antecedent and consequent is an ordered walk below.
    bool expectDeterministicImplication =
        implication && !branchingAntecedent && !branchingConsequent &&
        !hasPersistentDelay && !hasPersistentUnary && !hasPersistentUntil &&
        !hasPersistentRepetition && !antecedentSequence.ages.empty() &&
        !antecedentSequence.vacuousSuccess && !sequence.vacuousSuccess &&
        antecedentSequence.firstMatchBoundaries.empty() &&
        (!sequence.hasIntrinsicEndStrength ||
         consequentUniformIntrinsicEndStrong.has_value());
    if (localMonitor || (implication && !expectDeterministicImplication) ||
        (branchingSequence && !expectBoundedBranching) ||
        !sequence.firstMatchBoundaries.empty())
      return emitError(location)
                 << "expect currently requires one deterministic fixed "
                    "sequence, optionally with outer first_match, bounded "
                    "alternatives with at most one outer first_match, or an "
                    "implication/followed-by between deterministic "
                    "sequences, without locals or branching "
                    "match items",
             failure();
    auto donePath = sim::get<sim::metadata::ExpectDonePath>(op);
    auto resultPath = sim::get<sim::metadata::ExpectResultPath>(op);
    Value completed = donePath ? values.lookup(donePath.getValue()) : Value{};
    Value resultStorage =
        resultPath ? lvalues.lookup(resultPath.getValue()) : Value{};
    if (!resultStorage && resultPath)
      resultStorage = values.lookup(resultPath.getValue());
    if (!completed || !isa<sim::EventType>(completed.getType()) ||
        !resultStorage || !isa<sim::RefType>(resultStorage.getType()))
      return emitError(location) << "expect monitor has no completion captures",
             failure();

    function->setAttr(
        "home_region",
        sim::EventRegionAttr::get(function.getContext(), monitorHomeRegion));
    function->setAttr(
        "domain", sim::ExecutionDomainAttr::get(function.getContext(),
                                                sim::ExecutionDomain::Design));
    Block *successBlock = unit.addBlock();
    Block *failureBlock = unit.addBlock();
    Block *wait = unit.addBlock();
    Type expectStateType = builder.getI64Type();
    Value expectZero;
    SmallVector<Value> expectBranchingStateWords;
    if (expectBoundedBranching && !expectOneCycleBoolean) {
      expectZero = arith::ConstantOp::create(builder, location, expectStateType,
                                             builder.getI64IntegerAttr(0));
      size_t wordCount = (sequenceAlternatives.size() + 63) / 64;
      expectBranchingStateWords.reserve(wordCount);
      for (size_t word = 0; word < wordCount; ++word)
        expectBranchingStateWords.push_back(sim::SimRefAllocOp::create(
            builder, location,
            sim::RefType::get(function.getContext(), expectStateType),
            expectZero));
    }

    // Keep private start/completion bits so a final-phase coordinator can
    // close a started, still-pending one-shot evaluation with its implicit or
    // intrinsic strength without duplicating an ordinary-clock result.
    Value expectNotDone = arith::ConstantOp::create(
        builder, location, builder.getI1Type(), builder.getBoolAttr(false));
    Value expectDoneStorage = sim::SimRefAllocOp::create(
        builder, location,
        sim::RefType::get(function.getContext(), builder.getI1Type()),
        expectNotDone);
    Value expectStartedStorage = sim::SimRefAllocOp::create(
        builder, location,
        sim::RefType::get(function.getContext(), builder.getI1Type()),
        expectNotDone);
    // A started evaluation still pending at the end of simulation completes
    // with its operand's strength (IEEE 1800-2023 16.12.2). An implication is
    // vacuously true and a followed-by false while its antecedent is pending;
    // once the consequent starts, the consequent's strength decides.
    bool expectOperandStrong = implication
                                   ? (sequence.hasIntrinsicEndStrength
                                          ? *consequentUniformIntrinsicEndStrong
                                          : true)
                                   : expectEndStrong.value_or(true);
    auto pendingOuterResult = [&](bool operandResult) {
      return temporalNegation ? !operandResult : operandResult;
    };
    Value expectPendingStorage;
    if (implication)
      expectPendingStorage = sim::SimRefAllocOp::create(
          builder, location,
          sim::RefType::get(function.getContext(), builder.getI1Type()),
          arith::ConstantOp::create(
              builder, location, builder.getI1Type(),
              builder.getBoolAttr(pendingOuterResult(!followedBy))));
    auto design = function->getParentOfType<sim::SimDesignOp>();
    if (!design)
      return function.emitError(
                 "expect end-of-simulation completion requires a design"),
             failure();
    Value watcher, cancelled;
    Block *cancelledBlock = nullptr;
    if (disable) {
      cancelled = lvalues.lookup((resultPath.getValue() + ".cancelled").str());
      Value watcherStorage =
          lvalues.lookup((resultPath.getValue() + ".watcher").str());
      if (!cancelled || !watcherStorage)
        return emitError(location)
                   << "expect disable has no cancellation captures",
               failure();
      Location at = getSemanticLocation(disable);
      FailureOr<Value> initial = unit.lowerExpression(disable);
      if (failed(initial))
        return failure();
      FailureOr<Value> disabled = unit.truthValue(*initial, at);
      FailureOr<Value> observer = unit.bindObserver(disable);
      if (failed(disabled) || failed(observer))
        return failure();
      auto binding = observer->getDefiningOp<sim::SimObserverBindOp>();
      if (!binding)
        return emitError(at) << "expect disable has no observer", failure();
      for (Value capture : binding.getValues())
        if (isa<sim::RefType>(capture.getType()) &&
            !isStaticallyAllocatedOverrideTarget(capture))
          return emitError(at)
                     << "expect disable cannot observe an automatic variable",
                 failure();
      appendObserverRequest(function, concurrentCancelObserverRequestAttrName,
                            binding.getEvaluatorAttr());
      unsigned extraBegin = 2 + binding.getValues().size();
      // An unsampled pulse kills only an attempt already started. The
      // caller checks this marker before taking a queued result in Reactive.
      watcher = makeDisableActor(
          design, disable, binding, *disabled, "expect_cancel",
          sim::EventRegion::Active, {expectStartedStorage, cancelled},
          [&](OpBuilder &actor, Block &entry) {
            Type bit = actor.getI1Type();
            Value startedRef = entry.getArgument(extraBegin);
            Value cancelledRef = entry.getArgument(extraBegin + 1);
            Value started =
                sim::SimRefLoadOp::create(actor, at, bit, startedRef);
            Value previous =
                sim::SimRefLoadOp::create(actor, at, bit, cancelledRef);
            sim::SimRefStoreOp::create(
                actor, at, arith::OrIOp::create(actor, at, started, previous),
                cancelledRef);
            sim::SimRefStoreOp::create(
                actor, at,
                arith::ConstantOp::create(actor, at, bit,
                                          actor.getBoolAttr(false)),
                startedRef);
          });
      sim::SimRefStoreOp::create(builder, location, watcher, watcherStorage);
      cancelledBlock = unit.addBlock();
    }
    uint64_t expectNode = 0;
    if (auto nodeAttr = op->getAttrOfType<IntegerAttr>("node_id"))
      expectNode = nodeAttr.getValue().getZExtValue();
    uint64_t scopeID = 0;
    std::string parentHierarchy = function.getSymName().str();
    uint64_t parentID = function.getCodeUnitId().value_or(0);
    for (sim::SimCodeUnitDeclOp declaration :
         design.getBody().front().getOps<sim::SimCodeUnitDeclOp>()) {
      if (declaration.getId() != parentID)
        continue;
      scopeID = declaration.getScopeId();
      parentHierarchy = declaration.getHierarchicalName().str();
      break;
    }

    std::string finalSymbol =
        (function.getSymName() + ".$expect_eos." + Twine(expectNode)).str();
    std::string finalIdentity =
        (function.getSymName() + ".$expect_eos_identity." + Twine(expectNode))
            .str();
    uint64_t finalCodeUnitID = stableCodeUnitID(finalIdentity);
    std::string finalHierarchy =
        (Twine(parentHierarchy) + ".$expect_eos." + Twine(expectNode)).str();
    Value context = function.getBody().front().getArgument(0);
    SmallVector<Value> finalCaptures{context, completed, resultStorage,
                                     expectDoneStorage, expectStartedStorage};
    if (expectPendingStorage)
      finalCaptures.push_back(expectPendingStorage);
    SmallVector<Type> finalInputs;
    SmallVector<DictionaryAttr> finalArgumentAttrs;
    for (auto [index, capture] : llvm::enumerate(finalCaptures)) {
      finalInputs.push_back(capture.getType());
      SmallVector<NamedAttribute> metadata;
      if (auto argument = dyn_cast<BlockArgument>(capture);
          argument && argument.getOwner() == &function.getBody().front()) {
        if (DictionaryAttr source =
                function.getArgAttrDict(argument.getArgNumber()))
          llvm::append_range(metadata, source);
      }
      if (metadata.empty())
        metadata.push_back(
            sim::named<sim::metadata::CaptureKind>(sim::CaptureKindAttr::get(
                function.getContext(), index == 0 ? sim::CaptureKind::Context
                                                  : sim::CaptureKind::Formal)));
      if (isa<sim::RefType>(capture.getType()) &&
          !isStaticallyAllocatedOverrideTarget(capture) &&
          llvm::none_of(metadata, [](NamedAttribute attribute) {
            return attribute.getName() ==
                   sim::metadata::AutomaticReferenceCapture::getNameStr();
          }))
        metadata.push_back(sim::named<sim::metadata::AutomaticReferenceCapture>(
            builder.getUnitAttr()));
      finalArgumentAttrs.push_back(builder.getDictionaryAttr(metadata));
    }

    OpBuilder finalBuilder(function);
    finalBuilder.setInsertionPointAfter(function);
    sim::SimCodeUnitDeclOp::create(
        finalBuilder, location, finalCodeUnitID, scopeID, sim::EntryKind::Final,
        finalBuilder.getStringAttr(finalHierarchy),
        finalBuilder.getStringAttr("expect end-of-simulation coordinator"),
        finalBuilder.getUnitAttr());
    SmallVector<NamedAttribute> finalAttributes{
        sim::named<sim::metadata::Bindings>(finalBuilder.getArrayAttr({})),
        finalBuilder.getNamedAttr(
            "code_unit_id", finalBuilder.getI64IntegerAttr(finalCodeUnitID)),
        finalBuilder.getNamedAttr("internal", finalBuilder.getUnitAttr()),
        finalBuilder.getNamedAttr(
            "home_region", sim::EventRegionAttr::get(function.getContext(),
                                                     sim::EventRegion::Active)),
        finalBuilder.getNamedAttr(
            "domain", sim::ExecutionDomainAttr::get(
                          function.getContext(), sim::ExecutionDomain::Design)),
        sim::named<sim::metadata::HierarchicalName>(
            finalBuilder.getStringAttr(finalHierarchy)),
    };
    sim::SimFuncOp finalCoordinator = sim::SimFuncOp::create(
        finalBuilder, location, finalSymbol,
        FunctionType::get(function.getContext(), finalInputs, TypeRange{}),
        sim::EntryKind::Final, finalAttributes, finalArgumentAttrs);
    SymbolTable::setSymbolVisibility(finalCoordinator,
                                     SymbolTable::Visibility::Private);
    sim::mark<sim::metadata::ExpectEosCoordinator>(finalCoordinator);
    bool expectOuterStrong =
        temporalNegation ? !expectOperandStrong : expectOperandStrong;
    if (endStrength || temporalNegation) {
      sim::mark<sim::metadata::StrongWeakMonitor>(function);
      sim::set<sim::metadata::EndOfSimulationStrength>(
          function,
          builder.getStringAttr(expectOuterStrong ? "strong" : "weak"));
    }
    if (temporalNegation) {
      sim::set<sim::metadata::NegatedOperandEndOfSimulationStrength>(
          function,
          builder.getStringAttr(expectOperandStrong ? "strong" : "weak"));
    }
    sim::set<sim::metadata::ExpectOperandStrength>(
        finalCoordinator,
        builder.getStringAttr(expectOperandStrong ? "strong" : "weak"));
    Block &finalEntry = finalCoordinator.getBody().front();
    Block *checkPending = new Block;
    Block *completePending = new Block;
    Block *alreadyComplete = new Block;
    finalCoordinator.getBody().push_back(checkPending);
    finalCoordinator.getBody().push_back(completePending);
    finalCoordinator.getBody().push_back(alreadyComplete);
    OpBuilder finalEntryBuilder = OpBuilder::atBlockEnd(&finalEntry);
    Value wasCompleted = sim::SimRefLoadOp::create(finalEntryBuilder, location,
                                                   builder.getI1Type(),
                                                   finalEntry.getArgument(3));
    cf::CondBranchOp::create(finalEntryBuilder, location, wasCompleted,
                             alreadyComplete, checkPending);
    OpBuilder checkBuilder = OpBuilder::atBlockEnd(checkPending);
    Value wasStarted = sim::SimRefLoadOp::create(
        checkBuilder, location, builder.getI1Type(), finalEntry.getArgument(4));
    cf::CondBranchOp::create(checkBuilder, location, wasStarted,
                             completePending, alreadyComplete);
    OpBuilder completeBuilder = OpBuilder::atBlockEnd(completePending);
    Value finalResult =
        expectPendingStorage
            ? Value(sim::SimRefLoadOp::create(completeBuilder, location,
                                              builder.getI1Type(),
                                              finalEntry.getArgument(5)))
            : Value(arith::ConstantOp::create(
                  completeBuilder, location, builder.getI1Type(),
                  completeBuilder.getBoolAttr(!expectOuterStrong)));
    sim::SimRefStoreOp::create(completeBuilder, location, finalResult,
                               finalEntry.getArgument(2));
    Value nowComplete = arith::ConstantOp::create(
        completeBuilder, location, builder.getI1Type(),
        completeBuilder.getBoolAttr(true));
    sim::SimRefStoreOp::create(completeBuilder, location, nowComplete,
                               finalEntry.getArgument(3));
    sim::SimEventTriggerOp::create(completeBuilder, location,
                                   finalEntry.getArgument(1), Value{},
                                   completeBuilder.getBoolAttr(false),
                                   schedule::EventSiteAttr{}, UnitAttr{});
    sim::SimReturnOp::create(completeBuilder, location, ValueRange{});
    OpBuilder alreadyCompleteBuilder = OpBuilder::atBlockEnd(alreadyComplete);
    sim::SimReturnOp::create(alreadyCompleteBuilder, location, ValueRange{});
    sim::SimSpawnOp::create(builder, location,
                            finalCoordinator.getSymNameAttr(), finalCaptures,
                            ArrayAttr{}, ArrayAttr{});
    unit.emitBranch(wait);

    bool savedSampleAssertionValues = sampleAssertionValues;
    sampleAssertionValues = true;
    Operation *savedSampledClock = activeSampledClock;
    activeSampledClock = clock;
    llvm::scope_exit restoreSampling([&] {
      sampleAssertionValues = savedSampleAssertionValues;
      activeSampledClock = savedSampledClock;
    });
    auto markExpectStarted = [&] {
      Value started = arith::ConstantOp::create(
          builder, location, builder.getI1Type(), builder.getBoolAttr(true));
      sim::SimRefStoreOp::create(builder, location, started,
                                 expectStartedStorage);
    };
    auto guardExpectSample = [&]() -> LogicalResult {
      if (!cancelled)
        return success();
      // A disabled evaluation is neither a success nor a failure. The
      // blocked caller has no result to consume (LRM 28825–28829,
      // 32694–32705).
      llvm::SaveAndRestore<bool> unsampled(sampleAssertionValues, false);
      Location at = getSemanticLocation(disable);
      FailureOr<Value> current = unit.lowerExpression(disable);
      if (failed(current))
        return failure();
      FailureOr<Value> disableNow = unit.truthValue(*current, at);
      if (failed(disableNow))
        return failure();
      Value alreadyCancelled = sim::SimRefLoadOp::create(
          builder, at, builder.getI1Type(), cancelled);
      Value skip =
          arith::OrIOp::create(builder, at, alreadyCancelled, *disableNow);
      Block *active = unit.addBlock();
      cf::CondBranchOp::create(builder, at, skip, cancelledBlock, ValueRange{},
                               active, ValueRange{});
      unit.setCurrent(active);
      return success();
    };
    // One clock tick's sampled match of a sequence age. Alternatives sampled
    // at the same tick share `cache`, so a common predicate, case selector or
    // case guard is evaluated once.
    struct ExpectAgeCache {
      DenseMap<Operation *, Value> predicates;
      DenseMap<Attribute, Value> symbols;
      DenseMap<std::pair<Operation *, Operation *>, Value> caseGuards;
      DenseMap<Operation *, Value> selectors;
      void clear() {
        predicates.clear();
        symbols.clear();
        caseGuards.clear();
        selectors.clear();
      }
    };
    auto evaluateExpectAge = [&](const FixedSequenceAge &age,
                                 ExpectAgeCache &cache) -> FailureOr<Value> {
      Value trueValue = arith::ConstantOp::create(
          builder, location, builder.getI1Type(), builder.getBoolAttr(true));
      Value result = trueValue;
      auto evaluatePredicate = [&](Operation *predicate) -> FailureOr<Value> {
        if (auto found = cache.predicates.find(predicate);
            found != cache.predicates.end())
          return found->second;
        Attribute referencedSymbol;
        if (isa<semantic::SVNamedValueExpressionOp,
                semantic::SVHierarchicalValueExpressionOp>(predicate))
          referencedSymbol = predicate->getAttr("referenced_symbol");
        if (referencedSymbol) {
          if (auto found = cache.symbols.find(referencedSymbol);
              found != cache.symbols.end()) {
            cache.predicates[predicate] = found->second;
            return found->second;
          }
        }
        FailureOr<Value> value = unit.lowerExpression(predicate);
        if (failed(value))
          return failure();
        FailureOr<Value> truth =
            unit.truthValue(*value, getSemanticLocation(predicate));
        if (failed(truth))
          return failure();
        cache.predicates[predicate] = *truth;
        if (referencedSymbol)
          cache.symbols[referencedSymbol] = *truth;
        return *truth;
      };
      for (Operation *predicate : age.predicates) {
        FailureOr<Value> truth = evaluatePredicate(predicate);
        if (failed(truth))
          return failure();
        result = arith::AndIOp::create(builder, location, result, *truth);
      }
      for (Operation *predicate : age.negatedPredicates) {
        FailureOr<Value> truth = evaluatePredicate(predicate);
        if (failed(truth))
          return failure();
        Value negated =
            arith::XOrIOp::create(builder, location, *truth, trueValue);
        result = arith::AndIOp::create(builder, location, result, negated);
      }
      for (const FixedSequenceAge::CaseGuard &guard : age.caseGuards) {
        std::pair<Operation *, Operation *> key{guard.selector, guard.label};
        Value matched;
        if (auto found = cache.caseGuards.find(key);
            found != cache.caseGuards.end()) {
          matched = found->second;
        } else {
          Value selector;
          if (auto found = cache.selectors.find(guard.selector);
              found != cache.selectors.end()) {
            selector = found->second;
          } else {
            FailureOr<Value> lowered = unit.lowerExpression(guard.selector);
            if (failed(lowered))
              return failure();
            selector = *lowered;
            cache.selectors[guard.selector] = selector;
          }
          FailureOr<Value> comparison = unit.lowerCaseLabel(
              selector, selector.getType(), guard.selector, guard.label,
              semantic::SVCaseCondition::Normal);
          if (failed(comparison) || !comparison->getType().isInteger(1))
            return failure();
          matched = *comparison;
          cache.caseGuards[key] = matched;
        }
        if (guard.negated)
          matched =
              arith::XOrIOp::create(builder, location, matched, trueValue);
        result = arith::AndIOp::create(builder, location, result, matched);
      }
      return result;
    };

    if (expectOneCycleBoolean) {
      if (branchingSequence)
        sim::mark<sim::metadata::ExpectOneCycleBranching>(function);
      sim::set<sim::metadata::ExpectOneCycleAlternatives>(
          function, builder.getI64IntegerAttr(
                        branchingSequence ? sequenceAlternatives.size() : 1));
      Block *sample = unit.addBlock();
      unit.setCurrent(wait);
      if (failed(unit.emitEventSuspend(clock, sample)))
        return failure();
      wait->getTerminator()->setAttr(
          "resume_region", sim::EventRegionAttr::get(function.getContext(),
                                                     monitorResumeRegion));
      unit.setCurrent(sample);
      if (failed(guardExpectSample()))
        return failure();
      emitEvaluationCoverageHit();
      markExpectStarted();
      Value falseValue = arith::ConstantOp::create(
          builder, location, builder.getI1Type(), builder.getBoolAttr(false));
      ExpectAgeCache cache;
      auto evaluateAge = [&](const FixedSequenceAge &age) {
        return evaluateExpectAge(age, cache);
      };

      Value successAny = falseValue;
      auto accumulateAlternative = [&](const FixedSequence &alternative) {
        FailureOr<Value> matches = evaluateAge(alternative.ages.front());
        if (failed(matches))
          return failure();
        successAny =
            arith::OrIOp::create(builder, location, successAny, *matches);
        return success();
      };
      if (branchingSequence) {
        for (const FixedSequence &alternative : sequenceAlternatives)
          if (failed(accumulateAlternative(alternative)))
            return failure();
      } else if (failed(accumulateAlternative(sequence))) {
        return failure();
      }
      cf::CondBranchOp::create(builder, location, successAny, successBlock,
                               ValueRange{}, failureBlock, ValueRange{});
    } else if (expectBoundedBranching) {
      size_t horizon = 0;
      for (const FixedSequence &alternative : sequenceAlternatives)
        horizon = std::max(horizon, alternative.ages.size());
      sim::mark<sim::metadata::ExpectBoundedBranching>(function);
      sim::set<sim::metadata::ExpectBoundedAlternatives>(
          function, builder.getI64IntegerAttr(sequenceAlternatives.size()));
      sim::set<sim::metadata::ExpectBoundedHorizon>(
          function, builder.getI64IntegerAttr(horizon));
      sim::set<sim::metadata::ExpectBoundedStateWords>(
          function,
          builder.getI64IntegerAttr(expectBranchingStateWords.size()));

      Block *ageWait = wait;
      for (size_t age = 0; age < horizon; ++age) {
        Block *sample = unit.addBlock();
        unit.setCurrent(ageWait);
        if (failed(unit.emitEventSuspend(clock, sample)))
          return failure();
        ageWait->getTerminator()->setAttr(
            "resume_region", sim::EventRegionAttr::get(function.getContext(),
                                                       monitorResumeRegion));
        unit.setCurrent(sample);
        if (failed(guardExpectSample()))
          return failure();
        if (age == 0) {
          emitEvaluationCoverageHit();
          markExpectStarted();
        }

        Value falseValue = arith::ConstantOp::create(
            builder, location, builder.getI1Type(), builder.getBoolAttr(false));
        Value trueValue = arith::ConstantOp::create(
            builder, location, builder.getI1Type(), builder.getBoolAttr(true));
        SmallVector<Value> currentWords;
        if (age != 0)
          for (Value storage : expectBranchingStateWords)
            currentWords.push_back(sim::SimRefLoadOp::create(
                builder, location, expectStateType, storage));
        SmallVector<Value> nextWords(expectBranchingStateWords.size(),
                                     expectZero);
        Value successAny = falseValue;
        Value continueAny = falseValue;
        ExpectAgeCache cache;
        auto evaluateAge = [&](const FixedSequenceAge &sequenceAge) {
          return evaluateExpectAge(sequenceAge, cache);
        };

        for (auto [alternativeIndex, alternative] :
             llvm::enumerate(sequenceAlternatives)) {
          if (age >= alternative.ages.size())
            continue;
          Value active = trueValue;
          size_t wordIndex = alternativeIndex / 64;
          uint64_t bit = uint64_t{1} << (alternativeIndex % 64);
          Value mask =
              arith::ConstantOp::create(builder, location, expectStateType,
                                        builder.getI64IntegerAttr(bit));
          if (age != 0) {
            Value present = arith::AndIOp::create(
                builder, location, currentWords[wordIndex], mask);
            active = arith::CmpIOp::create(builder, location,
                                           arith::CmpIPredicate::ne, present,
                                           expectZero);
          }
          FailureOr<Value> matches = evaluateAge(alternative.ages[age]);
          if (failed(matches))
            return failure();
          Value advances =
              arith::AndIOp::create(builder, location, active, *matches);
          if (age + 1 == alternative.ages.size()) {
            successAny =
                arith::OrIOp::create(builder, location, successAny, advances);
          } else {
            continueAny =
                arith::OrIOp::create(builder, location, continueAny, advances);
            Value retained = arith::SelectOp::create(
                builder, location, advances, mask, expectZero);
            nextWords[wordIndex] = arith::OrIOp::create(
                builder, location, nextWords[wordIndex], retained);
          }
        }

        if (age + 1 != horizon)
          for (auto [storage, nextWord] :
               llvm::zip_equal(expectBranchingStateWords, nextWords))
            sim::SimRefStoreOp::create(builder, location, nextWord, storage);

        if (age + 1 == horizon) {
          cf::CondBranchOp::create(builder, location, successAny, successBlock,
                                   ValueRange{}, failureBlock, ValueRange{});
          continue;
        }
        Block *notSuccessful = unit.addBlock();
        Block *nextWait = unit.addBlock();
        cf::CondBranchOp::create(builder, location, successAny, successBlock,
                                 ValueRange{}, notSuccessful, ValueRange{});
        unit.setCurrent(notSuccessful);
        cf::CondBranchOp::create(builder, location, continueAny, nextWait,
                                 ValueRange{}, failureBlock, ValueRange{});
        ageWait = nextWait;
      }
    } else {
      // A deterministic sequence is one ordered walk of sampled ages. An
      // implication (IEEE 1800-2023 16.12.7) or followed-by (16.12.9) walks
      // its antecedent first: a mismatch there is vacuous success for
      // implication and failure for followed-by. The consequent starts on
      // the antecedent's last tick, or one clock later for |=> and #=#.
      struct ExpectStep {
        const FixedSequenceAge *age;
        Block *mismatch;
        bool waitsForClock;
      };
      SmallVector<ExpectStep> steps;
      size_t consequentStep = 0;
      if (implication) {
        for (const FixedSequenceAge &age : antecedentSequence.ages)
          steps.push_back(
              {&age, followedBy ? failureBlock : successBlock, true});
        consequentStep = steps.size();
      }
      for (auto [index, age] : llvm::enumerate(sequence.ages))
        steps.push_back(
            {&age, failureBlock, !implication || index != 0 || nonoverlapped});
      // An overlapped consequent samples the antecedent's tick, so it reuses
      // that tick's evaluated predicates.
      ExpectAgeCache cache;
      for (auto [index, step] : llvm::enumerate(steps)) {
        unit.setCurrent(wait);
        if (implication && index == consequentStep) {
          Value pending = arith::ConstantOp::create(
              builder, location, builder.getI1Type(),
              builder.getBoolAttr(pendingOuterResult(!expectOperandStrong)));
          sim::SimRefStoreOp::create(builder, location, pending,
                                     expectPendingStorage);
        }
        if (step.waitsForClock) {
          cache.clear();
          Block *sample = unit.addBlock();
          if (failed(unit.emitEventSuspend(clock, sample)))
            return failure();
          wait->getTerminator()->setAttr(
              "resume_region", sim::EventRegionAttr::get(function.getContext(),
                                                         monitorResumeRegion));
          unit.setCurrent(sample);
        }
        if (failed(guardExpectSample()))
          return failure();
        if (index == 0) {
          emitEvaluationCoverageHit();
          markExpectStarted();
        }
        FailureOr<Value> matches = evaluateExpectAge(*step.age, cache);
        if (failed(matches))
          return failure();
        Block *matched =
            index + 1 == steps.size() ? successBlock : unit.addBlock();
        Block *runItems =
            step.age->matchItems.empty() ? matched : unit.addBlock();
        cf::CondBranchOp::create(builder, location, *matches, runItems,
                                 ValueRange{}, step.mismatch, ValueRange{});
        if (runItems != matched) {
          unit.setCurrent(runItems);
          SmallVector<OutlinedMatchCall> calls;
          for (Operation *item : step.age->matchItems) {
            auto call = dyn_cast<semantic::SVCallExpressionOp>(item);
            if (!call)
              return emitError(getSemanticLocation(item))
                         << "expect match items must be subroutine calls",
                     failure();
            FailureOr<OutlinedMatchCall> callback = outlineSampledMatchCall(
                call, expectNode, [](StringRef) { return false; });
            if (failed(callback))
              return failure();
            calls.push_back(std::move(*callback));
          }
          if (failed(scheduleMatchCalls(calls, expectNode)))
            return failure();
          unit.emitBranch(matched);
        }
        wait = matched;
      }
    }
    auto finish = [&](Block *block, bool passed) {
      unit.setCurrent(block);
      Value result = arith::ConstantOp::create(
          builder, location, builder.getI1Type(), builder.getBoolAttr(passed));
      sim::SimRefStoreOp::create(builder, location, result, resultStorage);
      Value done = arith::ConstantOp::create(
          builder, location, builder.getI1Type(), builder.getBoolAttr(true));
      sim::SimRefStoreOp::create(builder, location, done, expectDoneStorage);
      sim::SimEventTriggerOp::create(builder, location, completed, Value{},
                                     builder.getBoolAttr(false),
                                     schedule::EventSiteAttr{}, UnitAttr{});
      sim::SimReturnOp::create(builder, location, ValueRange{});
    };
    finish(successBlock, !temporalNegation);
    finish(failureBlock, temporalNegation);
    if (cancelledBlock) {
      unit.setCurrent(cancelledBlock);
      Value yes = arith::ConstantOp::create(
          builder, location, builder.getI1Type(), builder.getBoolAttr(true));
      sim::SimRefStoreOp::create(builder, location, yes, cancelled);
      sim::SimRefStoreOp::create(builder, location, yes, expectDoneStorage);
      Block *done = unit.addBlock();
      sim::SimProcessControlOp::create(
          builder, location, sim::ProcessControlKind::Kill, watcher,
          ValueRange{}, schedule::ContinuationSiteAttr{}, done);
      unit.setCurrent(done);
      sim::SimReturnOp::create(builder, location, ValueRange{});
    }
    unit.setCurrent(unit.addBlock());
    return success();
  }
  // IEEE 1800 evaluates sampled predicates and monitor state in Observed.
  function->setAttr(
      "home_region",
      sim::EventRegionAttr::get(function.getContext(), monitorHomeRegion));

  auto isProceduralAge = [](const FixedSequenceAge &age) {
    return age.caseGuards.empty() && age.matchItems.empty();
  };
  // A matured attempt that spans several clock ticks completes weakly when
  // the simulation ends first, and does not observe a disable condition
  // between its ticks.
  bool proceduralMultiCycle =
      sequence.ages.size() != 1 || nonoverlapped ||
      (implication && antecedentSequence.ages.size() != 1);
  if (proceduralAttempt &&
      (expectMonitor || multiClockAttempt || localMonitor || firstMatch ||
       temporalNegation || abort || attemptControlled || killControlled ||
       actionControlled || branchingSequence || branchingAntecedent ||
       branchingConsequent || hasPersistentDelay || hasPersistentUnary ||
       hasPersistentUntil || hasPersistentRepetition ||
       !sequenceAlternatives.empty() || !antecedentAlternatives.empty() ||
       !consequentAlternatives.empty() || sequence.ages.empty() ||
       !llvm::all_of(sequence.ages, isProceduralAge) ||
       (implication &&
        (antecedentSequence.ages.empty() ||
         !llvm::all_of(antecedentSequence.ages, isProceduralAge))) ||
       (proceduralMultiCycle &&
        (disable || (!cover && !usesWeakSequenceCompletion())))))
    return emitError(location)
               << "procedural concurrent assertion attempts currently "
                  "require one same-clock deterministic sequence, "
                  "implication, or followed-by without locals, match items, "
                  "abort, or assertion control; one spanning several clock "
                  "ticks also requires weak completion and no disable iff",
           failure();

  stateType = builder.getI64Type();
  zero = arith::ConstantOp::create(builder, location, stateType,
                                   builder.getI64IntegerAttr(0));
  if (killControlled && !proceduralAttempt) {
    Value context = function.getBody().front().getArgument(0);
    auto initialKillEpoch = sim::SimAssertionKillEpochOp::create(
        builder, location, stateType, context, assertionControlID);
    sim::mark<sim::metadata::ConcurrentKillEpoch>(initialKillEpoch);
    killEpochStorage = sim::SimRefAllocOp::create(
        builder, location, sim::RefType::get(function.getContext(), stateType),
        initialKillEpoch);
    sim::mark<sim::metadata::ConcurrentKillEpochStorage>(
        killEpochStorage.getDefiningOp());
  }
  persistentStateOwner = hasPersistentDelay || hasPersistentUnary ||
                         hasPersistentUntil || hasPersistentRepetition;
  bool needsState =
      !proceduralAttempt &&
      ((disable && !persistentStateOwner && !branchingSequence &&
        !branchingAntecedent && !branchingConsequent) ||
       (abort && !abort.getIsSynchronous() && !persistentStateOwner) ||
       (!branchingSequence && sequence.ages.size() > 1) ||
       (implication && !branchingAntecedent && !branchingConsequent &&
        !hasPersistentDelay && !hasPersistentUnary && !hasPersistentUntil &&
        !hasPersistentRepetition &&
        (nonoverlapped || antecedentSequence.ages.size() > 1)));
  if (implication && antecedentHorizon > 1)
    sim::set<sim::metadata::BoundedAntecedentHorizon>(
        function, builder.getI64IntegerAttr(antecedentHorizon));
  if (needsState)
    stateStorage = sim::SimRefAllocOp::create(
        builder, location, sim::RefType::get(function.getContext(), stateType),
        zero);
  // An action-control change leaves an executing attempt unaffected (IEEE
  // 1800-2023 20.11, LRM 42105–42127). Save one bitset per action class
  // across the nonoverlapped handoff and multicycle consequents. Linear
  // monitors have one attempt per age, and uncontrolled paths need no bits.
  if (actionControlled && !branchingSequence && !branchingAntecedent &&
      !branchingConsequent && (consequentHorizon > 1 || nonoverlapped)) {
    attemptActionStateStorages.reserve(3);
    for (unsigned index = 0; index != 3; ++index) {
      Value storage = sim::SimRefAllocOp::create(
          builder, location,
          sim::RefType::get(function.getContext(), stateType), zero);
      sim::mark<sim::metadata::ConcurrentAttemptActionStateStorage>(
          storage.getDefiningOp());
      attemptActionStateStorages.push_back(storage);
    }
  }
  if (stateStorage)
    fixedStateStorages.push_back(stateStorage);
  llvm::append_range(fixedStateStorages, attemptActionStateStorages);
  if (windowSequence) {
    auto allocate = [&]() -> Value {
      auto type = sim::RefType::get(function.getContext(), stateType);
      auto ref = sim::SimRefAllocOp::create(builder, location, type, zero);
      fixedStateStorages.push_back(ref);
      return ref;
    };
    windowLive = allocate();
    for (const auto &term : windowSequence->terms) {
      auto &history = windowHistories.emplace_back();
      for (unsigned delay = 0; delay != term.maxDelay; ++delay)
        history.push_back(allocate());
    }
  }
  // The automaton counts the live attempts per state and the attempts that
  // pass or fail if the run ends. Disable and kill clear these counts.
  if (automaton) {
    for (size_t state = 0; state != automaton->states.size(); ++state) {
      automatonCounts.push_back(automatonRef());
      automatonNextCounts.push_back(automatonRef());
    }
    automatonPassesAtEnd = automatonRef();
    automatonFailsAtEnd = automatonRef();
    llvm::append_range(fixedStateStorages, automatonCounts);
    fixedStateStorages.push_back(automatonPassesAtEnd);
    fixedStateStorages.push_back(automatonFailsAtEnd);
  }

  if (disable && !proceduralAttempt) {
    // `disable iff` is unsampled and asynchronous. Bind its two-state truth
    // value as a computed observer: every false-to-true transition wakes a
    // cold Reactive actor which clears live attempts and advances an epoch.
    // Reactive reports capture that epoch and become no-ops when cancellation
    // overtakes an already queued callback in the same time slot.
    FailureOr<Value> current = unit.lowerExpression(disable);
    if (failed(current))
      return failure();
    FailureOr<Value> truth =
        unit.truthValue(*current, getSemanticLocation(disable));
    if (failed(truth))
      return failure();
    initialDisable = *truth;
    FailureOr<Value> observer = unit.bindObserver(disable);
    if (failed(observer))
      return emitError(getSemanticLocation(disable))
                 << "disable iff expression has no asynchronous observer; "
                    "its operands are not executable",
             failure();
    disableObserverBinding = observer->getDefiningOp<sim::SimObserverBindOp>();
    if (!disableObserverBinding)
      return emitError(getSemanticLocation(disable))
                 << "disable iff expression has no observer binding",
             failure();
    for (Value capture : disableObserverBinding.getValues())
      if (isa<sim::RefType>(capture.getType()) &&
          !isStaticallyAllocatedOverrideTarget(capture))
        return emitError(getSemanticLocation(disable))
                   << "disable iff cannot asynchronously observe an "
                      "automatic variable",
               failure();
    disableDesign = function->getParentOfType<sim::SimDesignOp>();
    appendObserverRequest(function, concurrentCancelObserverRequestAttrName,
                          disableObserverBinding.getEvaluatorAttr());
    disableEpoch = sim::SimRefAllocOp::create(
        builder, location, sim::RefType::get(function.getContext(), stateType),
        zero);
  }

  auto nodeAttr = op->getAttrOfType<IntegerAttr>("node_id");
  node = nodeAttr ? nodeAttr.getValue().getZExtValue() : 0;
  auto outlineReport =
      [&](bool passed, std::optional<ReportCallback> &report) -> LogicalResult {
    if (!observable || (!passed && cover))
      return success();
    // IEEE 1800-2023 40.2.2: a covered assertion needs its successes, so a
    // pass report exists whenever its success is a coverage point.
    IntegerAttr coveragePoint =
        passed ? cov::get<cov::AssertionPointIndex>(op) : IntegerAttr{};
    Operation *selected = nullptr;
    bool defaultFailure = false;
    if (passed && op.getHasPassAction())
      selected = children[prefix + 1];
    else if (!passed && op.getHasFailAction())
      selected = children[prefix + 1 + op.getHasPassAction()];
    else if (!passed && assertion)
      defaultFailure = true;
    if (selected && isa<semantic::SVEmptyStatementOp>(selected))
      selected = nullptr;
    if (!selected && !defaultFailure && !coveragePoint)
      return success();
    bool coverageOnly = !selected && !defaultFailure;

    Operation *outlined =
        defaultFailure || coverageOnly ? op.getOperation() : selected;
    unsigned ordinal = passed ? 0 : (defaultFailure ? 2 : 1);
    std::string identity = (function.getSymName() + ".$concurrent_report." +
                            Twine(node) + "." + Twine(ordinal))
                               .str();
    auto previousCodeUnit = sim::get<sim::metadata::ForkCodeUnitId>(outlined);
    sim::set<sim::metadata::ForkCodeUnitId>(
        outlined, builder.getI64IntegerAttr(stableCodeUnitID(identity)));
    if (defaultFailure)
      sim::mark<sim::metadata::DefaultAssertionFailure>(op);
    if (coverageOnly)
      sim::mark<sim::metadata::AssertionCoverageReport>(op);
    FailureOr<std::pair<sim::SimFuncOp, SmallVector<Value>>> callback = [&]() {
      SmallVector<std::pair<Operation *, Value>> frozenActionExpressions;
      outlined->walk([&](Operation *nested) {
        if (Value value = expressionCaptures.lookup(nested))
          frozenActionExpressions.emplace_back(nested, value);
      });
      return unit.outlineForkBranch(outlined, node, ordinal,
                                    /*captureReferences=*/true,
                                    frozenActionExpressions);
    }();
    if (defaultFailure)
      sim::remove<sim::metadata::DefaultAssertionFailure>(op);
    if (coverageOnly)
      sim::remove<sim::metadata::AssertionCoverageReport>(op);
    if (previousCodeUnit)
      sim::set<sim::metadata::ForkCodeUnitId>(outlined, previousCodeUnit);
    else
      sim::remove<sim::metadata::ForkCodeUnitId>(outlined);
    if (failed(callback))
      return failure();
    if (coveragePoint && !coverageOnly) {
      // The pass action's report also records the success, ahead of the
      // kill-epoch guard that splits this entry block.
      Block &entry = callback->first.getBody().front();
      OpBuilder hitBuilder = OpBuilder::atBlockBegin(&entry);
      Value enabled = arith::ConstantOp::create(hitBuilder, location,
                                                hitBuilder.getI1Type(),
                                                hitBuilder.getBoolAttr(true));
      sim::SimCoveragePointHitOp::create(
          hitBuilder, location, entry.getArgument(0), enabled, coveragePoint,
          sim::CoveragePointKindAttr::get(function.getContext(),
                                          sim::CoveragePointKind::Assertion));
    }

    callback->first->setAttr(
        "home_region", sim::EventRegionAttr::get(function.getContext(),
                                                 sim::EventRegion::Reactive));
    callback->first->setAttr(
        "domain", sim::ExecutionDomainAttr::get(function.getContext(),
                                                sim::ExecutionDomain::Design));
    ::talos::schedule::set<::talos::schedule::Field::ConcurrentReport>(
        callback->first, builder.getUnitAttr());
    ::talos::schedule::set<::talos::schedule::Field::DetachedControls>(
        callback->first, builder.getUnitAttr());
    guardReactiveCallback(
        callback->first, callback->second, location,
        sim::metadata::ConcurrentReportKillEpoch::getNameStr());
    report.emplace(ReportCallback{callback->first, std::move(callback->second),
                                  getSemanticLocation(outlined)});
    return success();
  };
  if (failed(outlineReport(true, passReport)) ||
      failed(outlineReport(false, failReport)))
    return failure();

  if (disable && !proceduralAttempt && !persistentStateOwner &&
      !branchingSequence && !branchingAntecedent && !branchingConsequent &&
      failed(outlineDisableObserver(fixedStateStorages)))
    return failure();

  if (proceduralAttempt) {
    Block *done = unit.addBlock();
    Block *currentAttempt = unit.addBlock();
    cf::CondBranchOp::create(builder, location, proceduralEpochCurrent,
                             currentAttempt, ValueRange{}, done, ValueRange{});
    unit.setCurrent(currentAttempt);

    // Waits for the next leading clock event and continues in `sample`.
    // Sampled predicates are evaluated in Observed.
    auto waitForClock = [&](Block *sample) -> LogicalResult {
      llvm::SmallPtrSet<Block *, 16> existing;
      for (Block &block : function.getBody())
        existing.insert(&block);
      Block *waitBlock = builder.getInsertionBlock();
      if (failed(unit.emitEventSuspend(clock, sample)))
        return failure();
      auto observed =
          sim::EventRegionAttr::get(function.getContext(), monitorResumeRegion);
      for (Block &block : function.getBody())
        if ((&block == waitBlock || !existing.contains(&block)) &&
            !block.empty() && sim::isSuspensionOp(&block.back()))
          block.back().setAttr("resume_region", observed);
      unit.setCurrent(sample);
      return success();
    };

    // IEEE 1800-2023 16.14.6: a matured instance begins its attempt at once
    // when its leading clock occurred in this time step, and otherwise at the
    // next occurrence. A procedure whose own event is that clock reaches the
    // assertion only in such a time step.
    if (!op.getStartsOnCurrentClock().value_or(false)) {
      // Any member of an event list is an occurrence of the clock (F.3.1).
      SmallVector<Operation *> members =
          clockEventList ? getChildren(clock) : SmallVector<Operation *>{clock};
      Value current;
      for (Operation *member : members) {
        auto event = cast<semantic::SVSignalEventControlOp>(member);
        Operation *source = getChildren(event).front();
        auto path = source->getAttrOfType<StringAttr>("referenced_path");
        auto descriptor =
            path ? descriptorIDs.find(path.getValue()) : descriptorIDs.end();
        FailureOr<Value> clockReference = unit.lowerExpression(source, true);
        if (failed(clockReference))
          return failure();
        Type element;
        if (auto reference = dyn_cast<sim::RefType>(clockReference->getType()))
          element = reference.getElementType();
        else if (auto net = dyn_cast<sim::NetType>(clockReference->getType()))
          element = net.getElementType();
        std::optional<unsigned> width =
            element ? sim::getPackedWidth(element) : std::nullopt;
        if (event.getHasIff() || descriptor == descriptorIDs.end() || !width ||
            *width == 0)
          return emitError(getSemanticLocation(member))
                     << "a procedural concurrent assertion whose leading clock "
                        "differs from the current procedural event requires a "
                        "static signal clock without iff",
                 failure();
        Value occurred = sim::SimClockingOutputCurrentOp::create(
            builder, location, *clockReference,
            static_cast<sim::EdgeKind>(event.getEdgeKind()), *width,
            ArrayRef<int64_t>{static_cast<int64_t>(descriptor->second)});
        current =
            current ? arith::OrIOp::create(builder, location, current, occurred)
                          .getResult()
                    : occurred;
      }
      Block *wait = unit.addBlock();
      Block *start = unit.addBlock();
      cf::CondBranchOp::create(builder, location, current, start, ValueRange{},
                               wait, ValueRange{});
      unit.setCurrent(wait);
      if (failed(waitForClock(start)))
        return failure();
    }
    if (disable) {
      FailureOr<Value> currentDisable = unit.lowerExpression(disable);
      if (failed(currentDisable))
        return failure();
      FailureOr<Value> disabled =
          unit.truthValue(*currentDisable, getSemanticLocation(disable));
      if (failed(disabled))
        return failure();
      Block *evaluate = unit.addBlock();
      cf::CondBranchOp::create(builder, getSemanticLocation(disable), *disabled,
                               done, ValueRange{}, evaluate, ValueRange{});
      unit.setCurrent(evaluate);
    }

    bool savedSampleAssertionValues = sampleAssertionValues;
    Operation *savedSampledClock = activeSampledClock;
    sampleAssertionValues = true;
    activeSampledClock = clock;
    llvm::scope_exit restoreSampling([&] {
      sampleAssertionValues = savedSampleAssertionValues;
      activeSampledClock = savedSampledClock;
    });

    DenseMap<Operation *, Value> predicateCache;
    auto evaluateAge = [&](const FixedSequenceAge &age) -> FailureOr<Value> {
      Value result = arith::ConstantOp::create(
          builder, location, builder.getI1Type(), builder.getBoolAttr(true));
      auto evaluatePredicate = [&](Operation *predicate) -> FailureOr<Value> {
        if (auto found = predicateCache.find(predicate);
            found != predicateCache.end())
          return found->second;
        FailureOr<Value> value = unit.lowerExpression(predicate);
        if (failed(value))
          return failure();
        FailureOr<Value> truth =
            unit.truthValue(*value, getSemanticLocation(predicate));
        if (failed(truth))
          return failure();
        predicateCache.try_emplace(predicate, *truth);
        return *truth;
      };
      for (Operation *predicate : age.predicates) {
        FailureOr<Value> truth = evaluatePredicate(predicate);
        if (failed(truth))
          return failure();
        result = arith::AndIOp::create(builder, location, result, *truth);
      }
      for (Operation *predicate : age.negatedPredicates) {
        FailureOr<Value> truth = evaluatePredicate(predicate);
        if (failed(truth))
          return failure();
        Value negated = arith::XOrIOp::create(
            builder, location, *truth,
            arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                      builder.getBoolAttr(true)));
        result = arith::AndIOp::create(builder, location, result, negated);
      }
      return result;
    };

    // IEEE 1800-2023 16.14.6: a matured attempt evaluates as a concurrent
    // attempt started on this clock tick, one sampled tick per sequence age.
    // An implication (16.12.7) or followed-by (16.12.9) walks its antecedent
    // first: a mismatch there is vacuous success for implication and failure
    // for followed-by. The consequent starts on the antecedent's last tick,
    // or one tick later for |=> and #=#.
    struct AttemptStep {
      const FixedSequenceAge *age;
      bool antecedent;
      bool waitsForClock;
    };
    SmallVector<AttemptStep> steps;
    if (implication)
      for (auto [index, age] : llvm::enumerate(antecedentSequence.ages))
        steps.push_back({&age, true, index != 0});
    for (auto [index, age] : llvm::enumerate(sequence.ages))
      steps.push_back(
          {&age, false, index != 0 || (implication && nonoverlapped)});
    Block *passedBlock = unit.addBlock();
    Block *failedBlock = unit.addBlock();
    Block *vacuous = followedBy ? failedBlock : passedBlock;
    for (auto [index, step] : llvm::enumerate(steps)) {
      if (step.waitsForClock) {
        predicateCache.clear();
        if (failed(waitForClock(unit.addBlock())))
          return failure();
      }
      FailureOr<Value> matches = evaluateAge(*step.age);
      if (failed(matches))
        return failure();
      Block *next = index + 1 == steps.size() ? passedBlock : unit.addBlock();
      cf::CondBranchOp::create(builder, location, *matches, next, ValueRange{},
                               step.antecedent ? vacuous : failedBlock,
                               ValueRange{});
      if (next != passedBlock)
        unit.setCurrent(next);
    }
    unit.setCurrent(passedBlock);
    scheduleResult(true);
    cf::BranchOp::create(builder, location, done);
    unit.setCurrent(failedBlock);
    scheduleResult(false);
    cf::BranchOp::create(builder, location, done);
    unit.setCurrent(done);
    sim::SimReturnOp::create(builder, location, ValueRange{});
    unit.setCurrent(unit.addBlock());
    return success();
  }

  if (windowSequence) {
    if (!endStrengthSource)
      endStrengthSource = property;
    if (failed(outlineEndOfSimulationReports({windowLive},
                                             windowSequence->horizon, 0,
                                             !usesWeakSequenceCompletion())))
      return failure();

    Block *wait = unit.addBlock();
    Block *sample = unit.addBlock();
    unit.emitBranch(wait);
    unit.setCurrent(wait);
    if (failed(unit.emitEventSuspend(clock, sample)))
      return failure();
    wait->getTerminator()->setAttr(
        "resume_region",
        sim::EventRegionAttr::get(function.getContext(), monitorResumeRegion));
    unit.setCurrent(sample);
    Value enabled = queryAttemptEnabledForCoverage();
    emitEvaluationCoverageHit(enabled);
    if (failed(cancelDisabledSample(wait, fixedStateStorages)) ||
        failed(cancelKilledSample(fixedStateStorages)))
      return failure();
    ensureAttemptEnabled(enabled);
    llvm::SaveAndRestore<bool> sampled(sampleAssertionValues, true);
    llvm::SaveAndRestore<Operation *> sampledClock(activeSampledClock, clock);

    Value one = arith::ConstantOp::create(builder, location, stateType,
                                          builder.getI64IntegerAttr(1));
    Value all = arith::ConstantOp::create(builder, location, stateType,
                                          builder.getI64IntegerAttr(-1));
    auto load = [&](Value ref) -> Value {
      return sim::SimRefLoadOp::create(builder, location, stateType, ref);
    };
    auto store = [&](Value value, Value ref) {
      sim::SimRefStoreOp::create(builder, location, value, ref);
    };
    auto shifted = [&](Value value) -> Value {
      return arith::ShLIOp::create(builder, location, value, one);
    };
    auto either = [&](Value lhs, Value rhs) -> Value {
      return arith::OrIOp::create(builder, location, lhs, rhs);
    };
    auto both = [&](Value lhs, Value rhs) -> Value {
      return arith::AndIOp::create(builder, location, lhs, rhs);
    };
    auto complement = [&](Value value) -> Value {
      return arith::XOrIOp::create(builder, location, value, all);
    };

    Value now = countNewAttempt(enabled);
    Value live = either(shifted(load(windowLive)), now);
    Value possibleLater = zero;
    Value prefix = now;
    // IEEE 1800-2023 16.9.2 (LRM 26022–26027) allows any endpoint in a
    // delay window. Each cell tracks which source ages reached a prefix.
    // A bit is retained while any path could still reach another term.
    for (auto [index, term] : llvm::enumerate(windowSequence->terms)) {
      Value candidates = term.minDelay == 0 ? prefix : zero;
      ArrayRef<Value> history = windowHistories[index];
      for (unsigned delay = term.maxDelay; delay != 0; --delay) {
        Value earlier = shifted(load(history[delay - 1]));
        if (delay >= term.minDelay)
          candidates = either(candidates, earlier);
        if (delay < term.maxDelay) {
          possibleLater = either(possibleLater, earlier);
          store(earlier, history[delay]);
        }
      }
      if (!history.empty()) {
        possibleLater = either(possibleLater, prefix);
        store(prefix, history.front());
      }
      FailureOr<Value> value = unit.lowerExpression(term.predicate);
      if (failed(value))
        return failure();
      FailureOr<Value> matches =
          unit.truthValue(*value, getSemanticLocation(term.predicate));
      if (failed(matches))
        return failure();
      prefix = arith::SelectOp::create(builder, location, *matches, candidates,
                                       zero);
    }
    Value successes = both(live, prefix);
    Value incomplete = both(live, complement(successes));
    Value failures = both(incomplete, complement(possibleLater));
    store(both(incomplete, possibleLater), windowLive);
    // Cover property records one success for each attempt (LRM 31246–31252),
    // even when many choices of delays reach the last term.
    auto report = [&](Value ages, bool passed) {
      if (!shouldScheduleResult(passed))
        return;
      for (unsigned age = windowSequence->horizon; age-- != 0;) {
        Value bit = arith::ConstantOp::create(
            builder, location, stateType,
            builder.getI64IntegerAttr(uint64_t{1} << age));
        Value hasResult = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::ne, both(ages, bit), zero);
        Block *matched = unit.addBlock();
        Block *next = unit.addBlock();
        cf::CondBranchOp::create(builder, location, hasResult, matched,
                                 ValueRange{}, next, ValueRange{});
        unit.setCurrent(matched);
        scheduleResult(passed);
        unit.emitBranch(next);
        unit.setCurrent(next);
      }
    };
    report(successes, true);
    report(failures, false);
    unit.emitBranch(wait);
    return success();
  }

  if (automaton) {
    endStrengthSource = property;
    if (failed(outlineEndOfSimulationReports({}, 0, 0, std::nullopt, true,
                                             "automaton_pass", {},
                                             automatonPassesAtEnd)) ||
        failed(outlineEndOfSimulationReports({}, 0, 0, std::nullopt, false,
                                             "automaton_fail", {},
                                             automatonFailsAtEnd)))
      return failure();
    Value abortActivation;
    auto hasLiveAttempts = [](OpBuilder &atBuilder, Location at, Value passes,
                              Value fails) -> Value {
      Value combined = arith::OrIOp::create(atBuilder, at, passes, fails);
      Value empty = arith::ConstantIntOp::create(atBuilder, at, 0, 64);
      return arith::CmpIOp::create(atBuilder, at, arith::CmpIPredicate::ne,
                                   combined, empty);
    };
    // Evaluate all asynchronous conditions against the same Preponed sample
    // before changing any live attempt (LRM 29708–29710, 29746–29764).
    if (!automaton->asyncAtoms.empty()) {
      Location at =
          getSemanticLocation(automaton->atoms[automaton->asyncAtoms.front()]);
      Value context = function.getBody().front().getArgument(0);
      Value preponedEvent = createPreponedSnapshotEvent(builder, at, context);
      SmallVector<sim::SimObserverBindOp> bindings;
      for (int atom : automaton->asyncAtoms) {
        Operation *condition = automaton->atoms[atom];
        FailureOr<Value> observer = unit.bindObserver(
            condition, preponedEvent, /*includeStaticDependencies=*/false);
        auto binding = succeeded(observer)
                           ? observer->getDefiningOp<sim::SimObserverBindOp>()
                           : sim::SimObserverBindOp{};
        if (!binding)
          return emitError(getSemanticLocation(condition))
                     << "asynchronous property abort expression has no "
                        "observer",
                 failure();
        for (Value capture : binding.getValues())
          if (isa<sim::RefType>(capture.getType()) &&
              !isStaticallyAllocatedOverrideTarget(capture))
            return emitError(getSemanticLocation(condition))
                       << "asynchronous property abort cannot observe an "
                          "automatic variable",
                   failure();
        appendObserverRequest(function, concurrentAbortObserverRequestAttrName,
                              binding.getEvaluatorAttr());
        bindings.push_back(binding);
      }

      SmallVector<Value> captures{context};
      DenseMap<Value, unsigned> captureIndices;
      captureIndices.try_emplace(context, 0);
      auto capture = [&](Value value) {
        auto [entry, inserted] =
            captureIndices.try_emplace(value, captures.size());
        if (inserted)
          captures.push_back(value);
        return entry->second;
      };
      SmallVector<SmallVector<unsigned>> observerIndices;
      for (auto binding : bindings) {
        auto &indices = observerIndices.emplace_back();
        for (Value value : binding.getValues())
          indices.push_back(capture(value));
      }
      std::optional<unsigned> activationIndex;
      if (bindings.size() > 1) {
        abortActivation = sim::SimEventCreateOp::create(
            builder, at, sim::EventType::get(function.getContext()));
        activationIndex = capture(abortActivation);
      }
      SmallVector<unsigned> countIndices, nextCountIndices;
      for (Value count : automatonCounts)
        countIndices.push_back(capture(count));
      for (Value count : automatonNextCounts)
        nextCountIndices.push_back(capture(count));
      unsigned passAtEndIndex = capture(automatonPassesAtEnd);
      unsigned failAtEndIndex = capture(automatonFailsAtEnd);
      for (const std::optional<ReportCallback> *report :
           {&passReport, &failReport})
        if (*report)
          for (Value value : (*report)->captures)
            capture(value);

      SmallVector<Type> inputs;
      SmallVector<DictionaryAttr> argumentAttrs;
      for (auto [index, value] : llvm::enumerate(captures)) {
        inputs.push_back(value.getType());
        SmallVector<NamedAttribute> metadata;
        if (auto argument = dyn_cast<BlockArgument>(value);
            argument && argument.getOwner() == &function.getBody().front())
          if (DictionaryAttr source =
                  function.getArgAttrDict(argument.getArgNumber()))
            llvm::append_range(metadata, source);
        if (metadata.empty())
          metadata.push_back(
              sim::named<sim::metadata::CaptureKind>(sim::CaptureKindAttr::get(
                  function.getContext(), index == 0 ? sim::CaptureKind::Context
                                                    : sim::CaptureKind::Formal)));
        if (isa<sim::RefType>(value.getType()) &&
            !isStaticallyAllocatedOverrideTarget(value))
          metadata.push_back(sim::named<sim::metadata::AutomaticReferenceCapture>(
              builder.getUnitAttr()));
        argumentAttrs.push_back(builder.getDictionaryAttr(metadata));
      }

      auto design = function->getParentOfType<sim::SimDesignOp>();
      uint64_t scopeID = 0;
      std::string parentHierarchy = function.getSymName().str();
      uint64_t parentID = function.getCodeUnitId().value_or(0);
      for (sim::SimCodeUnitDeclOp declaration :
           design.getBody().front().getOps<sim::SimCodeUnitDeclOp>())
        if (declaration.getId() == parentID) {
          scopeID = declaration.getScopeId();
          parentHierarchy = declaration.getHierarchicalName().str();
          break;
        }
      std::string suffix = (".$property_abort." + Twine(node)).str();
      std::string hierarchy = parentHierarchy + suffix;
      uint64_t actorID =
          stableCodeUnitID((function.getSymName() + suffix + ".identity").str());
      OpBuilder outlineBuilder(function);
      outlineBuilder.setInsertionPoint(function);
      sim::SimCodeUnitDeclOp::create(
          outlineBuilder, at, actorID, scopeID, sim::EntryKind::Fork,
          outlineBuilder.getStringAttr(hierarchy),
          outlineBuilder.getStringAttr("concurrent property abort observer"),
          outlineBuilder.getUnitAttr());
      SmallVector<NamedAttribute> attributes{
          sim::named<sim::metadata::Bindings>(outlineBuilder.getArrayAttr({})),
          outlineBuilder.getNamedAttr("code_unit_id",
                                      outlineBuilder.getI64IntegerAttr(actorID)),
          outlineBuilder.getNamedAttr("internal", outlineBuilder.getUnitAttr()),
          outlineBuilder.getNamedAttr(
              "home_region",
              sim::EventRegionAttr::get(function.getContext(),
                                        sim::EventRegion::Reactive)),
          outlineBuilder.getNamedAttr(
              "domain", sim::ExecutionDomainAttr::get(
                            function.getContext(), sim::ExecutionDomain::Design)),
          sim::named<sim::metadata::HierarchicalName>(
              outlineBuilder.getStringAttr(hierarchy)),
      };
      sim::SimFuncOp actor = sim::SimFuncOp::create(
          outlineBuilder, at, (function.getSymName() + suffix).str(),
          FunctionType::get(function.getContext(), inputs, TypeRange{}),
          sim::EntryKind::Fork, attributes, argumentAttrs);
      SymbolTable::setSymbolVisibility(actor, SymbolTable::Visibility::Private);
      ::talos::schedule::set<::talos::schedule::Field::ConcurrentAbort>(
          actor, builder.getUnitAttr());
      sim::mark<sim::metadata::ConcurrentAbortCounted>(actor);
      ::talos::schedule::set<::talos::schedule::Field::DetachedControls>(
          actor, builder.getUnitAttr());
      ::talos::schedule::set<::talos::schedule::Field::PrioritySignalResume>(
          actor, builder.getUnitAttr());

      Block &entry = actor.getBody().front();
      Block *waitAbort = new Block;
      Block *current = new Block;
      actor.getBody().push_back(waitAbort);
      actor.getBody().push_back(current);
      OpBuilder actorBuilder = OpBuilder::atBlockEnd(&entry);
      cf::BranchOp::create(actorBuilder, at, waitAbort);
      auto newBlock = [&]() {
        Block *block = new Block;
        actor.getBody().push_back(block);
        return block;
      };
      auto actorHasLiveAttempts = [&]() -> Value {
        Value pendingPasses = sim::SimRefLoadOp::create(
            actorBuilder, at, stateType, entry.getArgument(passAtEndIndex));
        Value pendingFails = sim::SimRefLoadOp::create(
            actorBuilder, at, stateType, entry.getArgument(failAtEndIndex));
        return hasLiveAttempts(actorBuilder, at, pendingPasses, pendingFails);
      };
      actorBuilder.setInsertionPointToEnd(waitAbort);
      auto resumeRegion = sim::EventRegionAttr::get(function.getContext(),
                                                    sim::EventRegion::Reactive);
      if (activationIndex) {
        // Idle monitors wait for a clock to start an attempt. Only a live
        // monitor subscribes to the shared Preponed snapshot (LRM 29708–29710).
        Block *waitStart = newBlock();
        Block *waitSnapshot = newBlock();
        Value live = actorHasLiveAttempts();
        cf::CondBranchOp::create(actorBuilder, at, live, waitSnapshot,
                                 waitStart);
        actorBuilder.setInsertionPointToEnd(waitStart);
        sim::SimSuspendEventOp::create(
            actorBuilder, at, entry.getArgument(*activationIndex), ValueRange{},
            schedule::ContinuationSiteAttr{}, resumeRegion, current);
        actorBuilder.setInsertionPointToEnd(waitSnapshot);
      }

      auto binding = bindings.front();
      SmallVector<Value> reboundValues;
      for (unsigned index : observerIndices.front())
        reboundValues.push_back(entry.getArgument(index));
      auto rebound = sim::SimObserverBindOp::create(
          actorBuilder, at, binding.getResult().getType(),
          binding.getEvaluatorAttr(), reboundValues,
          binding.getCaptureCountAttr());
      if (bindings.size() > 1) {
        // Register the snapshot dependency even when this is the only
        // assertion in the design. Resume on every live publication so the
        // decision tree uses all predicates from that same sample.
        ::talos::schedule::set<observerEventPrimaryAttrName>(
            rebound, actorBuilder.getUnitAttr());
      }
      Value initialFalse = arith::ConstantIntOp::create(actorBuilder, at, 0, 1);
      SmallVector<Value> observed{rebound.getResult(), initialFalse};
      auto abortWait = sim::SimSuspendObserveOp::create(
          actorBuilder, at, observed, 0,
          ArrayRef<int32_t>{static_cast<int32_t>(sim::EdgeKind::Posedge)},
          ArrayRef<int32_t>{-1}, schedule::ContinuationSiteAttr{}, resumeRegion,
          current);
      if (bindings.size() == 1) {
        // One condition can retain the level-true observer and skip false
        // samples without waking the monitor.
        ::talos::schedule::set<
            ::talos::schedule::Field::ConcurrentAbortLevelTrue>(
            abortWait, actorBuilder.getUnitAttr());
      }

      auto integerIn = [&](int64_t value) -> Value {
        return arith::ConstantOp::create(actorBuilder, at, stateType,
                                         actorBuilder.getI64IntegerAttr(value));
      };
      auto loadIn = [&](Value reference) -> Value {
        return sim::SimRefLoadOp::create(actorBuilder, at, stateType, reference);
      };
      auto storeIn = [&](Value value, Value reference) {
        sim::SimRefStoreOp::create(actorBuilder, at, value, reference);
      };
      auto addIn = [&](Value count, Value target) {
        storeIn(arith::AddIOp::create(actorBuilder, at, loadIn(target), count),
                target);
      };

      actorBuilder.setInsertionPointToEnd(current);
      if (activationIndex) {
        // A previously live attempt can finish in Observed before this wake.
        Block *evaluate = newBlock();
        Value live = actorHasLiveAttempts();
        cf::CondBranchOp::create(actorBuilder, at, live, evaluate, waitAbort);
        current = evaluate;
        actorBuilder.setInsertionPointToEnd(current);
      }
      DenseMap<int, Value> sampledConditions;
      for (auto [atom, binding, indices] :
           llvm::zip_equal(automaton->asyncAtoms, bindings, observerIndices)) {
        if (bindings.size() == 1) {
          sampledConditions[atom] = arith::ConstantOp::create(
              actorBuilder, at, actorBuilder.getI1Type(),
              actorBuilder.getBoolAttr(true));
          continue;
        }
        SmallVector<Value> args{entry.getArgument(0)};
        for (unsigned index :
             ArrayRef<unsigned>(indices).take_front(binding.getCaptureCount()))
          args.push_back(entry.getArgument(index));
        sampledConditions[atom] =
            sim::SimCallOp::create(
                actorBuilder, at, TypeRange{actorBuilder.getI1Type()},
                binding.getEvaluatorAttr(), args, ArrayAttr{}, ArrayAttr{})
                .getResult(0);
      }
      for (unsigned index : nextCountIndices)
        storeIn(integerIn(0), entry.getArgument(index));
      auto resultSlot = [&]() -> Value {
        OpBuilder::InsertionGuard guard(actorBuilder);
        actorBuilder.setInsertionPoint(entry.getTerminator());
        return sim::SimRefAllocOp::create(
            actorBuilder, at,
            sim::RefType::get(function.getContext(), stateType), integerIn(0));
      };
      Value passes = resultSlot(), vacuousPasses = resultSlot(),
            fails = resultSlot();
      for (Value slot : {passes, vacuousPasses, fails})
        storeIn(integerIn(0), slot);
      for (auto [index, state] : llvm::enumerate(automaton->states)) {
        Value count = loadIn(entry.getArgument(countIndices[index]));
        if (state.abortRoot < 0) {
          addIn(count, entry.getArgument(nextCountIndices[index]));
          continue;
        }
        Block *next = newBlock();
        DenseMap<int, Block *> decisions;
        auto blockOf = [&](auto &&self, int nodeIndex) -> Block * {
          auto [found, inserted] = decisions.try_emplace(nodeIndex, nullptr);
          if (!inserted)
            return found->second;
          Block *block = found->second = newBlock();
          const auto &node = automaton->nodes[nodeIndex];
          if (node.atom >= 0) {
            Block *no = self(self, node.whenFalse);
            Block *yes = self(self, node.whenTrue);
            actorBuilder.setInsertionPointToEnd(block);
            cf::CondBranchOp::create(actorBuilder, at,
                                     sampledConditions.lookup(node.atom), yes,
                                     ValueRange{}, no, ValueRange{});
          } else {
            actorBuilder.setInsertionPointToEnd(block);
            int target = node.whenFalse;
            Value result =
                target >= 0 ? entry.getArgument(nextCountIndices[target])
                : target == PropertyAutomaton::kPass        ? passes
                : target == PropertyAutomaton::kVacuousPass ? vacuousPasses
                                                            : fails;
            addIn(count, result);
            cf::BranchOp::create(actorBuilder, at, next);
          }
          return block;
        };
        Block *branch = blockOf(blockOf, state.abortRoot);
        actorBuilder.setInsertionPointToEnd(current);
        Value live = arith::CmpIOp::create(
            actorBuilder, at, arith::CmpIPredicate::ne, count, integerIn(0));
        cf::CondBranchOp::create(actorBuilder, at, live, branch, ValueRange{},
                                 next, ValueRange{});
        current = next;
        actorBuilder.setInsertionPointToEnd(current);
      }
      for (auto [old, next] : llvm::zip_equal(countIndices, nextCountIndices))
        storeIn(loadIn(entry.getArgument(next)), entry.getArgument(old));
      Value actionState;
      if (actionControlled)
        actionState = sim::SimAssertionActionStateOp::create(
            actorBuilder, at, actorBuilder.getI32Type(), entry.getArgument(0),
            assertionControlID);
      auto reportAll = [&](Value slot, bool passed, bool vacuous) {
        std::optional<ReportCallback> &report =
            passed ? passReport : failReport;
        if (!report)
          return;
        Block *loop = newBlock();
        Block *body = newBlock();
        Block *next = newBlock();
        Value remaining = loop->addArgument(stateType, at);
        Value count = loadIn(slot);
        if (actionState) {
          int32_t mask = passed ? (vacuous ? 2 : 1) : 4;
          auto constant = [&](int32_t value) -> Value {
            return arith::ConstantOp::create(
                actorBuilder, at, actorBuilder.getI32Type(),
                actorBuilder.getI32IntegerAttr(value));
          };
          Value selected = arith::AndIOp::create(actorBuilder, at, actionState,
                                                 constant(mask));
          Value permitted =
              arith::CmpIOp::create(actorBuilder, at, arith::CmpIPredicate::ne,
                                    selected, constant(0));
          count = arith::SelectOp::create(actorBuilder, at, permitted, count,
                                          integerIn(0));
        }
        cf::BranchOp::create(actorBuilder, at, loop, ValueRange{count});
        actorBuilder.setInsertionPointToEnd(loop);
        Value more =
            arith::CmpIOp::create(actorBuilder, at, arith::CmpIPredicate::ne,
                                  remaining, integerIn(0));
        cf::CondBranchOp::create(actorBuilder, at, more, body, ValueRange{},
                                 next, ValueRange{});
        actorBuilder.setInsertionPointToEnd(body);
        SmallVector<Value> reportOperands;
        for (Value value : report->captures) {
          Value argument = entry.getArgument(captureIndices.lookup(value));
          reportOperands.push_back(argument);
          if (value == disableEpoch || value == killEpochStorage)
            reportOperands.push_back(loadIn(argument));
        }
        sim::SimSpawnOp::create(actorBuilder, report->location,
                                report->function.getSymNameAttr(),
                                reportOperands, ArrayAttr{}, ArrayAttr{});
        cf::BranchOp::create(actorBuilder, at, loop,
                             ValueRange{arith::SubIOp::create(
                                 actorBuilder, at, remaining, integerIn(1))});
        current = next;
        actorBuilder.setInsertionPointToEnd(current);
      };
      reportAll(passes, true, false);
      reportAll(vacuousPasses, true, true);
      reportAll(fails, false, false);
      // The end-of-run counts follow the attempts that moved.
      actorBuilder.setInsertionPointToEnd(current);
      Value atEndPass = integerIn(0), atEndFail = integerIn(0);
      for (auto [state, description] : llvm::enumerate(automaton->states)) {
        Value &total = description.passesAtEnd ? atEndPass : atEndFail;
        total = arith::AddIOp::create(
            actorBuilder, at, total,
            loadIn(entry.getArgument(countIndices[state])));
      }
      sim::SimRefStoreOp::create(actorBuilder, at, atEndPass,
                                 entry.getArgument(passAtEndIndex));
      sim::SimRefStoreOp::create(actorBuilder, at, atEndFail,
                                 entry.getArgument(failAtEndIndex));
      cf::BranchOp::create(actorBuilder, at, waitAbort);

      sim::SimSpawnOp::create(builder, at, actor.getSymNameAttr(), captures,
                              ArrayAttr{}, ArrayAttr{});
    }

    Block *wait = unit.addBlock();
    Block *sample = unit.addBlock();
    unit.emitBranch(wait);
    unit.setCurrent(wait);
    if (failed(unit.emitEventSuspend(clock, sample)))
      return failure();
    // The clock occurrence samples in Preponed; evaluation resumes in Observed.
    wait->getTerminator()->setAttr(
        "resume_region",
        sim::EventRegionAttr::get(function.getContext(), monitorResumeRegion));
    unit.setCurrent(sample);
    Value attemptEnabled = queryAttemptEnabledForCoverage();
    emitEvaluationCoverageHit(attemptEnabled);
    Value actionState = queryActionState();
    if (failed(cancelDisabledSample(wait, fixedStateStorages)) ||
        failed(cancelKilledSample(fixedStateStorages)))
      return failure();
    bool savedSampleAssertionValues = sampleAssertionValues;
    sampleAssertionValues = true;
    Operation *savedSampledClock = activeSampledClock;
    activeSampledClock = clock;
    llvm::scope_exit restoreSampling([&] {
      sampleAssertionValues = savedSampleAssertionValues;
      activeSampledClock = savedSampledClock;
    });
    ensureAttemptEnabled(attemptEnabled);

    // The sampled truth of every atom is one letter of the property's word.
    SmallVector<Value> atoms;
    for (Operation *atom : automaton->atoms) {
      FailureOr<Value> value = unit.lowerExpression(atom);
      FailureOr<Value> truth =
          succeeded(value) ? unit.truthValue(*value, getSemanticLocation(atom))
                           : FailureOr<Value>(failure());
      if (failed(truth))
        return failure();
      atoms.push_back(*truth);
    }
    auto load = [&](Value reference) -> Value {
      return sim::SimRefLoadOp::create(builder, location, stateType, reference);
    };
    auto store = [&](Value value, Value reference) {
      sim::SimRefStoreOp::create(builder, location, value, reference);
    };
    auto addTo = [&](Value reference, Value amount) {
      store(arith::AddIOp::create(builder, location, load(reference), amount),
            reference);
    };
    auto integer = [&](int64_t value) -> Value {
      return arith::ConstantOp::create(builder, location, stateType,
                                       builder.getI64IntegerAttr(value));
    };
    Value starts = gateNewAttempt(
        arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                  builder.getBoolAttr(true)),
        attemptEnabled);
    addTo(automatonCounts.front(),
          arith::SelectOp::create(builder, location, starts, integer(1), zero));
    for (Value next : automatonNextCounts)
      store(zero, next);
    Value passes = automatonRef();
    Value vacuousPasses = automatonRef();
    Value fails = automatonRef();

    // Step each state with attempts: one decision per atom it depends on.
    for (auto [index, state] : llvm::enumerate(automaton->states)) {
      Value count = load(automatonCounts[index]);
      Value live = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ne, count, zero);
      Block *done = unit.addBlock();
      DenseMap<int, Block *> nodeBlocks;
      std::function<Block *(int)> blockOf = [&](int node) -> Block * {
        if (Block *known = nodeBlocks.lookup(node))
          return known;
        Block *block = unit.addBlock();
        nodeBlocks[node] = block;
        const PropertyAutomaton::Node &decision = automaton->nodes[node];
        if (decision.atom >= 0) {
          Block *whenFalse = blockOf(decision.whenFalse);
          Block *whenTrue = blockOf(decision.whenTrue);
          unit.setCurrent(block);
          cf::CondBranchOp::create(builder, location, atoms[decision.atom],
                                   whenTrue, ValueRange{}, whenFalse,
                                   ValueRange{});
          return block;
        }
        unit.setCurrent(block);
        Value target =
            decision.whenFalse >= 0
                ? automatonNextCounts[decision.whenFalse]
                : decision.whenFalse == PropertyAutomaton::kPass  ? passes
                  : decision.whenFalse == PropertyAutomaton::kFail ? fails
                                                                   : vacuousPasses;
        addTo(target, count);
        cf::BranchOp::create(builder, location, done);
        return block;
      };
      Block *entry = builder.getInsertionBlock();
      Block *root = blockOf(state.root);
      unit.setCurrent(entry);
      cf::CondBranchOp::create(builder, location, live, root, ValueRange{}, done,
                               ValueRange{});
      unit.setCurrent(done);
    }
    for (auto [current, next] :
         llvm::zip_equal(automatonCounts, automatonNextCounts))
      store(load(next), current);

    // What the attempts still live would report if the run ended here.
    Value atEndPass = zero, atEndFail = zero;
    for (auto [index, state] : llvm::enumerate(automaton->states)) {
      Value &total = state.passesAtEnd ? atEndPass : atEndFail;
      total = arith::AddIOp::create(builder, location, total,
                                    load(automatonCounts[index]));
    }
    Value wakeAbort;
    if (abortActivation) {
      Value previousPass = load(automatonPassesAtEnd);
      Value previousFail = load(automatonFailsAtEnd);
      Value wasLive =
          hasLiveAttempts(builder, location, previousPass, previousFail);
      Value live = hasLiveAttempts(builder, location, atEndPass, atEndFail);
      Value trueValue = arith::ConstantIntOp::create(builder, location, 1, 1);
      Value wasIdle =
          arith::XOrIOp::create(builder, location, wasLive, trueValue);
      wakeAbort = arith::AndIOp::create(builder, location, wasIdle, live);
    }
    store(atEndPass, automatonPassesAtEnd);
    store(atEndFail, automatonFailsAtEnd);
    if (wakeAbort) {
      Block *notify = unit.addBlock();
      Block *continueClock = unit.addBlock();
      cf::CondBranchOp::create(builder, location, wakeAbort, notify,
                               continueClock);
      unit.setCurrent(notify);
      sim::SimEventTriggerOp::create(builder, location, abortActivation,
                                     Value{}, builder.getBoolAttr(false),
                                     schedule::EventSiteAttr{}, UnitAttr{});
      unit.emitBranch(continueClock);
      unit.setCurrent(continueClock);
    }

    // Each attempt that finished on this letter reports once (16.14.1), and a
    // vacuous success is a success for a cover too (16.14.3).
    auto reportAll = [&](Value counter, bool passed, bool vacuous) {
      Value permitted = gateActionResult(
          arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                    builder.getBoolAttr(true)),
          actionState, passed, vacuous);
      Block *loop = unit.addBlock();
      Block *report = unit.addBlock();
      Block *after = unit.addBlock();
      cf::CondBranchOp::create(builder, location, permitted, loop, ValueRange{},
                               after, ValueRange{});
      unit.setCurrent(loop);
      Value remaining = load(counter);
      cf::CondBranchOp::create(
          builder, location,
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                remaining, zero),
          report, ValueRange{}, after, ValueRange{});
      unit.setCurrent(report);
      scheduleResult(passed);
      store(arith::SubIOp::create(builder, location, remaining, integer(1)),
            counter);
      cf::BranchOp::create(builder, location, loop);
      unit.setCurrent(after);
    };
    reportAll(passes, true, false);
    reportAll(vacuousPasses, true, true);
    reportAll(fails, false, false);
    cf::BranchOp::create(builder, location, wait);
    return success();
  }

  std::optional<bool> intrinsicOperandStrengthOverride;
  if (explicitConsequentEndStrong)
    intrinsicOperandStrengthOverride = explicitConsequentEndStrong;
  else if (temporalNegation && hasPersistentUnary)
    intrinsicOperandStrengthOverride = persistentUnary.eventually;
  else if (temporalNegation && hasPersistentUntil)
    intrinsicOperandStrengthOverride = persistentUntil.strong;
  else if (deterministicImplicationNeedsEOS &&
           sequence.intrinsicEndStrong.has_value())
    intrinsicOperandStrengthOverride = sequence.intrinsicEndStrong;
  else if (plainEndStrong)
    intrinsicOperandStrengthOverride = plainEndStrong;
  // Aggregate monitors own their live state and final dispatcher. Still run
  // the shared setup to record switched strength metadata, but make its
  // bounded-state age range empty so it cannot capture their placeholder
  // stateStorage value.
  size_t firstEndOfSimulationAge = persistentStateOwner ? sequence.ages.size()
                                   : implication && nonoverlapped ? 0
                                                                  : 1;
  if (!branchingSequence && !branchingAntecedent && !branchingConsequent &&
      failed(outlineEndOfSimulationReports(
          {stateStorage}, sequence.ages.size(), firstEndOfSimulationAge,
          intrinsicOperandStrengthOverride,
          /*completionPassedOverride=*/
          std::nullopt,
          /*identitySuffix=*/{}, attemptActionStateStorages)))
    return failure();
  if (localMonitor && implication && antecedentSequence.ages.size() > 1 &&
      failed(outlineEndOfSimulationReports(
          {stateStorage}, sequence.ages.size() + antecedentSequence.ages.size(),
          sequence.ages.size() + 1,
          /*operandStrongOverride=*/std::nullopt,
          /*completionPassedOverride=*/!followedBy,
          /*identitySuffix=*/"antecedent_no_match")))
    return failure();

  if (abort && !abort.getIsSynchronous() && !persistentStateOwner) {
    // Asynchronous aborts need a persistent observer in addition to the
    // clocked monitor. Its evaluator reads only the once-per-slot Preponed
    // plane and is invoked by the private snapshot event; the clocked path
    // below handles the attempt beginning on a clock where that sampled
    // condition is already true.
    Value context = function.getBody().front().getArgument(0);
    Value preponedEvent = createPreponedSnapshotEvent(
        builder, getSemanticLocation(abortCondition), context);
    FailureOr<Value> observer =
        unit.bindObserver(abortCondition, preponedEvent,
                          /*includeStaticDependencies=*/false);
    if (failed(observer))
      return emitError(getSemanticLocation(abortCondition))
                 << "asynchronous property abort expression has no observer; "
                    "its operands are not executable",
             failure();
    auto observerBinding = observer->getDefiningOp<sim::SimObserverBindOp>();
    if (!observerBinding)
      return emitError(getSemanticLocation(abortCondition))
                 << "asynchronous property abort expression has no observer "
                    "binding",
             failure();
    for (Value capture : observerBinding.getValues())
      if (isa<sim::RefType>(capture.getType()) &&
          !isStaticallyAllocatedOverrideTarget(capture))
        return emitError(getSemanticLocation(abortCondition))
                   << "asynchronous property abort cannot observe an "
                      "automatic variable",
               failure();

    auto design = function->getParentOfType<sim::SimDesignOp>();
    appendObserverRequest(function, concurrentAbortObserverRequestAttrName,
                          observerBinding.getEvaluatorAttr());
    if (!design || !stateStorage)
      return function.emitError(
                 "asynchronous property abort outlining requires a design "
                 "and monitor state"),
             failure();

    auto nodeAttr = op->getAttrOfType<IntegerAttr>("node_id");
    uint64_t node = nodeAttr ? nodeAttr.getValue().getZExtValue() : 0;
    std::string symbol =
        (function.getSymName() + ".$concurrent_abort." + Twine(node)).str();
    std::string identity =
        (function.getSymName() + ".$concurrent_abort_observer." + Twine(node))
            .str();
    uint64_t codeUnitID = stableCodeUnitID(identity);
    uint64_t scopeID = 0;
    std::string parentHierarchy = function.getSymName().str();
    uint64_t parentID = function.getCodeUnitId().value_or(0);
    for (sim::SimCodeUnitDeclOp declaration :
         design.getBody().front().getOps<sim::SimCodeUnitDeclOp>()) {
      if (declaration.getId() != parentID)
        continue;
      scopeID = declaration.getScopeId();
      parentHierarchy = declaration.getHierarchicalName().str();
      break;
    }
    std::string hierarchy =
        (Twine(parentHierarchy) + ".$concurrent_abort." + Twine(node)).str();

    bool accepted =
        abort.getAction() == semantic::SVAssertionAbortAction::Accept;
    bool reportedPassed = temporalNegationOutsideAbort ? !accepted : accepted;
    std::optional<ReportCallback> *selectedReport =
        reportedPassed ? &passReport : &failReport;

    SmallVector<Value> captures{context};
    unsigned observerCaptureBegin = captures.size();
    llvm::append_range(captures, observerBinding.getValues());
    unsigned stateStorageIndex = captures.size();
    captures.push_back(stateStorage);
    SmallVector<unsigned> selectedCaptureIndices;
    auto appendReportCaptures = [&](const std::optional<ReportCallback> &report,
                                    SmallVector<unsigned> &indices) {
      if (!report)
        return;
      for (Value capture : report->captures) {
        if (isa<sim::ContextType>(capture.getType())) {
          indices.push_back(0);
          continue;
        }
        indices.push_back(captures.size());
        captures.push_back(capture);
      }
    };
    appendReportCaptures(*selectedReport, selectedCaptureIndices);
    SmallVector<Type> inputs;
    SmallVector<DictionaryAttr> argumentAttrs;
    for (Value capture : captures) {
      inputs.push_back(capture.getType());
      SmallVector<NamedAttribute> metadata;
      if (auto argument = dyn_cast<BlockArgument>(capture);
          argument && argument.getOwner() == &function.getBody().front()) {
        if (DictionaryAttr source =
                function.getArgAttrDict(argument.getArgNumber()))
          llvm::append_range(metadata, source);
      }
      if (metadata.empty())
        metadata.push_back(
            sim::named<sim::metadata::CaptureKind>(sim::CaptureKindAttr::get(
                function.getContext(), sim::CaptureKind::Formal)));
      if (isa<sim::RefType>(capture.getType()) &&
          !isStaticallyAllocatedOverrideTarget(capture))
        metadata.push_back(sim::named<sim::metadata::AutomaticReferenceCapture>(
            builder.getUnitAttr()));
      argumentAttrs.push_back(builder.getDictionaryAttr(metadata));
    }

    OpBuilder outlineBuilder(function);
    outlineBuilder.setInsertionPoint(function);
    sim::SimCodeUnitDeclOp::create(
        outlineBuilder, getSemanticLocation(abort), codeUnitID, scopeID,
        sim::EntryKind::Fork, outlineBuilder.getStringAttr(hierarchy),
        outlineBuilder.getStringAttr("concurrent assertion abort observer"),
        outlineBuilder.getUnitAttr());
    SmallVector<NamedAttribute> attributes{
        sim::named<sim::metadata::Bindings>(outlineBuilder.getArrayAttr({})),
        outlineBuilder.getNamedAttr(
            "code_unit_id", outlineBuilder.getI64IntegerAttr(codeUnitID)),
        outlineBuilder.getNamedAttr("internal", outlineBuilder.getUnitAttr()),
        outlineBuilder.getNamedAttr(
            "home_region",
            sim::EventRegionAttr::get(function.getContext(),
                                      sim::EventRegion::Reactive)),
        outlineBuilder.getNamedAttr(
            "domain", sim::ExecutionDomainAttr::get(
                          function.getContext(), sim::ExecutionDomain::Design)),
        sim::named<sim::metadata::HierarchicalName>(
            outlineBuilder.getStringAttr(hierarchy)),
    };
    sim::SimFuncOp actor = sim::SimFuncOp::create(
        outlineBuilder, getSemanticLocation(abort), symbol,
        FunctionType::get(function.getContext(), inputs, TypeRange{}),
        sim::EntryKind::Fork, attributes, argumentAttrs);
    SymbolTable::setSymbolVisibility(actor, SymbolTable::Visibility::Private);
    ::talos::schedule::set<::talos::schedule::Field::ConcurrentAbort>(
        actor, builder.getUnitAttr());
    ::talos::schedule::set<::talos::schedule::Field::DetachedControls>(
        actor, builder.getUnitAttr());
    ::talos::schedule::set<::talos::schedule::Field::PrioritySignalResume>(
        actor, builder.getUnitAttr());

    Block &entry = actor.getBody().front();
    Block *waitAbort = new Block;
    Block *abortLiveAttempts = new Block;
    actor.getBody().push_back(waitAbort);
    actor.getBody().push_back(abortLiveAttempts);
    OpBuilder entryBuilder = OpBuilder::atBlockEnd(&entry);
    cf::BranchOp::create(entryBuilder, getSemanticLocation(abort), waitAbort);

    OpBuilder waitBuilder = OpBuilder::atBlockEnd(waitAbort);
    SmallVector<Value> reboundValues;
    for (unsigned index = observerCaptureBegin; index != stateStorageIndex;
         ++index)
      reboundValues.push_back(entry.getArgument(index));
    auto reboundObserver = sim::SimObserverBindOp::create(
        waitBuilder, getSemanticLocation(abortCondition),
        observerBinding.getResult().getType(),
        observerBinding.getEvaluatorAttr(), reboundValues,
        observerBinding.getCaptureCountAttr());
    Value initialFalse = arith::ConstantOp::create(
        waitBuilder, getSemanticLocation(abortCondition),
        waitBuilder.getI1Type(), waitBuilder.getBoolAttr(false));
    SmallVector<Value> observed{reboundObserver.getResult(), initialFalse};
    auto abortWait = sim::SimSuspendObserveOp::create(
        waitBuilder, getSemanticLocation(abortCondition), observed, 0,
        ArrayRef<int32_t>{static_cast<int32_t>(sim::EdgeKind::Posedge)},
        ArrayRef<int32_t>{-1}, schedule::ContinuationSiteAttr{},
        sim::EventRegionAttr::get(function.getContext(),
                                  sim::EventRegion::Reactive),
        abortLiveAttempts);
    ::talos::schedule::set<::talos::schedule::Field::ConcurrentAbortLevelTrue>(
        abortWait, builder.getUnitAttr());

    Block *currentBlock = abortLiveAttempts;
    Value liveState;
    {
      OpBuilder abortBuilder = OpBuilder::atBlockEnd(currentBlock);
      liveState = sim::SimRefLoadOp::create(
          abortBuilder, getSemanticLocation(abort), stateType,
          entry.getArgument(stateStorageIndex));
    }
    // Oldest attempts complete first. The abort result is vacuous; an outer
    // temporal negation flips its truth while preserving that classification.
    // Every resulting cover-property success still executes the pass action.
    if (*selectedReport) {
      for (uint64_t age = sequence.ages.size(); age-- > 1;) {
        Block *reportBlock = new Block;
        Block *continuation = new Block;
        actor.getBody().push_back(reportBlock);
        actor.getBody().push_back(continuation);
        OpBuilder currentBuilder = OpBuilder::atBlockEnd(currentBlock);
        Value mask = arith::ConstantOp::create(
            currentBuilder, getSemanticLocation(abort), stateType,
            currentBuilder.getI64IntegerAttr(uint64_t{1} << age));
        Value present = arith::AndIOp::create(
            currentBuilder, getSemanticLocation(abort), liveState, mask);
        Value active = arith::CmpIOp::create(
            currentBuilder, getSemanticLocation(abort),
            arith::CmpIPredicate::ne, present,
            arith::ConstantOp::create(currentBuilder,
                                      getSemanticLocation(abort), stateType,
                                      currentBuilder.getI64IntegerAttr(0)));
        cf::CondBranchOp::create(currentBuilder, getSemanticLocation(abort),
                                 active, reportBlock, ValueRange{},
                                 continuation, ValueRange{});
        OpBuilder reportBuilder = OpBuilder::atBlockEnd(reportBlock);
        SmallVector<Value> reportCaptures;
        for (auto [capture, index] : llvm::zip_equal(
                 (*selectedReport)->captures, selectedCaptureIndices)) {
          Value argument = entry.getArgument(index);
          reportCaptures.push_back(argument);
          if (capture == disableEpoch || capture == killEpochStorage)
            reportCaptures.push_back(sim::SimRefLoadOp::create(
                reportBuilder, (*selectedReport)->location, stateType,
                argument));
        }
        sim::SimSpawnOp::create(reportBuilder, (*selectedReport)->location,
                                (*selectedReport)->function.getSymNameAttr(),
                                reportCaptures, ArrayAttr{}, ArrayAttr{});
        cf::BranchOp::create(reportBuilder, getSemanticLocation(abort),
                             continuation);
        currentBlock = continuation;
      }
    }
    OpBuilder finishBuilder = OpBuilder::atBlockEnd(currentBlock);
    Value abortZero = arith::ConstantOp::create(
        finishBuilder, getSemanticLocation(abort), stateType,
        finishBuilder.getI64IntegerAttr(0));
    sim::SimRefStoreOp::create(finishBuilder, getSemanticLocation(abort),
                               abortZero, entry.getArgument(stateStorageIndex));
    cf::BranchOp::create(finishBuilder, getSemanticLocation(abort), waitAbort);

    sim::SimSpawnOp::create(builder, getSemanticLocation(abort),
                            actor.getSymNameAttr(), captures, ArrayAttr{},
                            ArrayAttr{});
  }

  if (hasPersistentDelay) {
    sim::mark<sim::metadata::PersistentDelayMonitor>(function);
    sim::set<sim::metadata::PersistentDelayMinimum>(
        function, builder.getI64IntegerAttr(persistentDelay.minimum));
    sim::set<sim::metadata::PersistentDelayPrefixHorizon>(
        function,
        builder.getI64IntegerAttr(persistentDelay.prefix.ages.size()));
    sim::mark<sim::metadata::PersistentDelayAggregateTokens>(function);
    sim::set<sim::metadata::SvaTransitionNormalForm>(
        function, builder.getStringAttr("canonical-minimal"));
    if (implication) {
      sim::mark<sim::metadata::PersistentDelayImplication>(function);
      if (nonoverlapped)
        sim::mark<sim::metadata::PersistentDelayNonoverlapped>(function);
    }
    bool retainEveryCoverEndpoint = coverSequence && !firstMatch;
    if (retainEveryCoverEndpoint)
      sim::mark<sim::metadata::PersistentDelayAllMatches>(function);

    Value prefixStateStorage;
    if (persistentDelay.prefix.ages.size() > 1)
      prefixStateStorage = sim::SimRefAllocOp::create(
          builder, location,
          sim::RefType::get(function.getContext(), stateType), zero);
    Value warmupStorage;
    if (persistentDelay.minimum != 0)
      warmupStorage = sim::SimRefAllocOp::create(
          builder, location,
          sim::RefType::get(function.getContext(), stateType), zero);
    Value delayedActivationStorage;
    if (implication && nonoverlapped)
      delayedActivationStorage = sim::SimRefAllocOp::create(
          builder, location,
          sim::RefType::get(function.getContext(), stateType), zero);
    Value eligibleStorage = sim::SimRefAllocOp::create(
        builder, location, sim::RefType::get(function.getContext(), stateType),
        zero);

    SmallVector<Value> delayStateStorages;
    if (prefixStateStorage)
      delayStateStorages.push_back(prefixStateStorage);
    if (warmupStorage)
      delayStateStorages.push_back(warmupStorage);
    if (delayedActivationStorage)
      delayStateStorages.push_back(delayedActivationStorage);
    delayStateStorages.push_back(eligibleStorage);
    if (failed(outlineDisableObserver(delayStateStorages)))
      return failure();

    SmallVector<Value> abortCounts{eligibleStorage};
    SmallVector<Value> abortBitsets;
    if (prefixStateStorage)
      abortBitsets.push_back(prefixStateStorage);
    if (warmupStorage)
      abortBitsets.push_back(warmupStorage);
    if (delayedActivationStorage)
      abortBitsets.push_back(delayedActivationStorage);
    FailureOr<std::optional<PersistentAbortPlan>> persistentAbort =
        preparePersistentAbort(abortCounts, abortBitsets);
    if (failed(persistentAbort))
      return failure();

    bool weakCompletion = usesWeakSequenceCompletion();
    SmallVector<Value> endCounts;
    SmallVector<Value> endBitsets;
    // A sequence used by assert/assume is weak unless explicitly qualified;
    // other directives are strong. A successful cover-property completion
    // executes its pass action. Cover-sequence match accounting stays separate.
    if (!weakCompletion || !coverSequence) {
      endCounts.push_back(eligibleStorage);
      if (prefixStateStorage)
        endBitsets.push_back(prefixStateStorage);
      if (warmupStorage)
        endBitsets.push_back(warmupStorage);
      if (delayedActivationStorage)
        endBitsets.push_back(delayedActivationStorage);
    }
    StringRef completionTag = weakCompletion ? "delay_weak" : "delay_strong";
    if (failed(outlineCountedEndOfSimulation(endCounts, endBitsets,
                                             weakCompletion, completionTag,
                                             sequenceCompletionSource)))
      return failure();

    Block *wait = unit.addBlock();
    Block *sample = unit.addBlock();
    unit.emitBranch(wait);
    unit.setCurrent(wait);
    if (failed(unit.emitEventSuspend(clock, sample)))
      return failure();
    wait->getTerminator()->setAttr(
        "resume_region",
        sim::EventRegionAttr::get(function.getContext(), monitorResumeRegion));
    unit.setCurrent(sample);
    Value attemptEnabled = queryAttemptEnabledForCoverage();
    emitEvaluationCoverageHit(attemptEnabled);

    if (failed(cancelDisabledSample(wait, delayStateStorages)))
      return failure();
    if (failed(cancelKilledSample(delayStateStorages)))
      return failure();

    bool savedSampleAssertionValues = sampleAssertionValues;
    sampleAssertionValues = true;
    Operation *savedSampledClock = activeSampledClock;
    activeSampledClock = clock;
    llvm::scope_exit restoreSampling([&] {
      sampleAssertionValues = savedSampleAssertionValues;
      activeSampledClock = savedSampledClock;
    });

    ensureAttemptEnabled(attemptEnabled);
    Value currentAttemptCount = countNewAttempt(attemptEnabled);
    if (failed(
            abortPersistentSample(wait, *persistentAbort, currentAttemptCount)))
      return failure();

    Value trueValue = arith::ConstantOp::create(
        builder, location, builder.getI1Type(), builder.getBoolAttr(true));
    Value one = arith::ConstantOp::create(builder, location, stateType,
                                          builder.getI64IntegerAttr(1));
    DenseMap<Operation *, Value> predicateCache;
    DenseMap<Attribute, Value> symbolicPredicateCache;
    auto evaluateAge = [&](const FixedSequenceAge &age) -> FailureOr<Value> {
      Value result = trueValue;
      auto evaluatePredicate = [&](Operation *predicate) -> FailureOr<Value> {
        if (auto found = predicateCache.find(predicate);
            found != predicateCache.end())
          return found->second;
        Attribute referencedSymbol;
        if (isa<semantic::SVNamedValueExpressionOp,
                semantic::SVHierarchicalValueExpressionOp>(predicate))
          referencedSymbol = predicate->getAttr("referenced_symbol");
        if (referencedSymbol) {
          if (auto found = symbolicPredicateCache.find(referencedSymbol);
              found != symbolicPredicateCache.end()) {
            predicateCache[predicate] = found->second;
            return found->second;
          }
        }
        FailureOr<Value> value = unit.lowerExpression(predicate);
        if (failed(value))
          return failure();
        FailureOr<Value> truth =
            unit.truthValue(*value, getSemanticLocation(predicate));
        if (failed(truth))
          return failure();
        predicateCache[predicate] = *truth;
        if (referencedSymbol)
          symbolicPredicateCache[referencedSymbol] = *truth;
        return *truth;
      };
      for (Operation *predicate : age.predicates) {
        FailureOr<Value> truth = evaluatePredicate(predicate);
        if (failed(truth))
          return failure();
        result = arith::AndIOp::create(builder, location, result, *truth);
      }
      for (Operation *predicate : age.negatedPredicates) {
        FailureOr<Value> truth = evaluatePredicate(predicate);
        if (failed(truth))
          return failure();
        Value negated =
            arith::XOrIOp::create(builder, location, *truth, trueValue);
        result = arith::AndIOp::create(builder, location, result, negated);
      }
      return result;
    };
    auto selectCount = [&](Value condition, Value count) {
      return arith::SelectOp::create(builder, location, condition, count, zero)
          .getResult();
    };
    auto addCount = [&](Value &target, Value count) {
      target = arith::AddIOp::create(builder, location, target, count);
    };

    Value prefixState =
        prefixStateStorage
            ? sim::SimRefLoadOp::create(builder, location, stateType,
                                        prefixStateStorage)
                  .getResult()
            : zero;
    Value nextPrefixState = zero;
    Value completedPrefix = zero;
    Value failedPrefix = zero;
    Value prefixActive = attemptEnabled ? attemptEnabled : trueValue;
    Value antecedentResultCount = zero;
    if (implication) {
      FailureOr<Value> antecedent =
          evaluateAge(antecedentSequence.ages.front());
      if (failed(antecedent))
        return failure();
      Value antecedentFails =
          arith::XOrIOp::create(builder, location, *antecedent, trueValue);
      Value activeAntecedent = gateNewAttempt(*antecedent, attemptEnabled);
      Value activeAntecedentFails =
          gateNewAttempt(antecedentFails, attemptEnabled);
      antecedentResultCount = selectCount(activeAntecedentFails, one);
      Value triggered = selectCount(activeAntecedent, one);
      if (delayedActivationStorage) {
        Value delayedActivation = sim::SimRefLoadOp::create(
            builder, location, stateType, delayedActivationStorage);
        prefixActive =
            arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                  delayedActivation, zero);
        sim::SimRefStoreOp::create(builder, location, triggered,
                                   delayedActivationStorage);
      } else {
        prefixActive = activeAntecedent;
      }
    }

    for (uint64_t age = 1; age < persistentDelay.prefix.ages.size(); ++age) {
      Value mask = arith::ConstantOp::create(
          builder, location, stateType,
          builder.getI64IntegerAttr(uint64_t{1} << age));
      Value present =
          arith::AndIOp::create(builder, location, prefixState, mask);
      Value active = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ne, present, zero);
      FailureOr<Value> matches = evaluateAge(persistentDelay.prefix.ages[age]);
      if (failed(matches))
        return failure();
      Value advances =
          arith::AndIOp::create(builder, location, active, *matches);
      Value notMatches =
          arith::XOrIOp::create(builder, location, *matches, trueValue);
      Value fails =
          arith::AndIOp::create(builder, location, active, notMatches);
      addCount(failedPrefix, selectCount(fails, one));
      if (age + 1 == persistentDelay.prefix.ages.size()) {
        addCount(completedPrefix, selectCount(advances, one));
      } else {
        Value nextMask = arith::ConstantOp::create(
            builder, location, stateType,
            builder.getI64IntegerAttr(uint64_t{1} << (age + 1)));
        Value advanced = selectCount(advances, nextMask);
        nextPrefixState =
            arith::OrIOp::create(builder, location, nextPrefixState, advanced);
      }
    }

    FailureOr<Value> starts = evaluateAge(persistentDelay.prefix.ages.front());
    if (failed(starts))
      return failure();
    Value advances =
        arith::AndIOp::create(builder, location, *starts, prefixActive);
    Value failedStart = arith::AndIOp::create(
        builder, location,
        arith::XOrIOp::create(builder, location, *starts, trueValue),
        prefixActive);
    addCount(failedPrefix, selectCount(failedStart, one));
    if (persistentDelay.prefix.ages.size() == 1) {
      addCount(completedPrefix, selectCount(advances, one));
    } else {
      Value firstMask = arith::ConstantOp::create(builder, location, stateType,
                                                  builder.getI64IntegerAttr(2));
      Value started = selectCount(advances, firstMask);
      nextPrefixState =
          arith::OrIOp::create(builder, location, nextPrefixState, started);
      sim::SimRefStoreOp::create(builder, location, nextPrefixState,
                                 prefixStateStorage);
    }

    Value matured = completedPrefix;
    if (warmupStorage) {
      Value warmup = sim::SimRefLoadOp::create(builder, location, stateType,
                                               warmupStorage);
      Value matureMask = arith::ConstantOp::create(
          builder, location, stateType,
          builder.getI64IntegerAttr(uint64_t{1}
                                    << (persistentDelay.minimum - 1)));
      Value matureBit =
          arith::AndIOp::create(builder, location, warmup, matureMask);
      Value isMature = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ne, matureBit, zero);
      matured = selectCount(isMature, one);
      Value shifted = arith::ShLIOp::create(builder, location, warmup, one);
      uint64_t queueMask =
          (uint64_t{1} << persistentDelay.minimum) - uint64_t{1};
      Value mask = arith::ConstantOp::create(
          builder, location, stateType, builder.getI64IntegerAttr(queueMask));
      Value retained = arith::AndIOp::create(builder, location, shifted, mask);
      Value entered = selectCount(
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                completedPrefix, zero),
          one);
      Value nextWarmup =
          arith::OrIOp::create(builder, location, retained, entered);
      sim::SimRefStoreOp::create(builder, location, nextWarmup, warmupStorage);
    }

    Value eligible = sim::SimRefLoadOp::create(builder, location, stateType,
                                               eligibleStorage);
    Value eligibleNow =
        arith::AddIOp::create(builder, location, eligible, matured);
    FailureOr<Value> terminal = evaluateAge(persistentDelay.terminal);
    if (failed(terminal))
      return failure();
    Value successCount = selectCount(*terminal, eligibleNow);
    Value nextEligible =
        retainEveryCoverEndpoint
            ? eligibleNow
            : arith::SelectOp::create(builder, location, *terminal, zero,
                                      eligibleNow)
                  .getResult();
    sim::SimRefStoreOp::create(builder, location, nextEligible,
                               eligibleStorage);
    scheduleCount(successCount, true);
    if (implication) {
      scheduleCount(failedPrefix, false);
      // A false followed-by antecedent is an operand failure. Under temporal
      // negation it becomes a vacuous outer success, whose cover pass action
      // still executes even though vacuity is accounted separately.
      if (shouldScheduleResult(!followedBy))
        scheduleCount(antecedentResultCount, !followedBy);
    } else {
      scheduleCount(failedPrefix, false);
    }
    cf::BranchOp::create(builder, location, wait);
    return success();
  }

  if (hasPersistentUnary) {
    StringRef spelling =
        semantic::stringifySVAssertionUnaryOperator(persistentUnary.kind);
    sim::mark<sim::metadata::PersistentUnaryMonitor>(function);
    sim::set<sim::metadata::PersistentUnaryKind>(
        function, builder.getStringAttr(spelling));
    sim::set<sim::metadata::PersistentUnaryMinimum>(
        function, builder.getI64IntegerAttr(persistentUnary.minimum));
    sim::mark<sim::metadata::PersistentUnaryAggregateTokens>(function);
    sim::set<sim::metadata::SvaTransitionNormalForm>(
        function, builder.getStringAttr("canonical-minimal"));
    if (implication) {
      sim::mark<sim::metadata::PersistentUnaryImplication>(function);
      if (nonoverlapped)
        sim::mark<sim::metadata::PersistentUnaryNonoverlapped>(function);
    }

    Value eligibleStorage = sim::SimRefAllocOp::create(
        builder, location, sim::RefType::get(function.getContext(), stateType),
        zero);
    Value immatureStorage;
    if (persistentUnary.minimum != 0)
      immatureStorage = sim::SimRefAllocOp::create(
          builder, location,
          sim::RefType::get(function.getContext(), stateType), zero);
    Value handoffStorage;
    if (implication && nonoverlapped) {
      handoffStorage = sim::SimRefAllocOp::create(
          builder, location,
          sim::RefType::get(function.getContext(), stateType), zero);
      sim::mark<sim::metadata::PersistentImplicationHandoff>(
          handoffStorage.getDefiningOp());
    }

    SmallVector<Value> unaryStateStorages{eligibleStorage};
    if (immatureStorage)
      unaryStateStorages.push_back(immatureStorage);
    if (handoffStorage)
      unaryStateStorages.push_back(handoffStorage);
    if (failed(outlineDisableObserver(unaryStateStorages)))
      return failure();
    SmallVector<Value> unaryBitsetStorages;
    if (immatureStorage)
      unaryBitsetStorages.push_back(immatureStorage);
    if (handoffStorage)
      unaryBitsetStorages.push_back(handoffStorage);
    FailureOr<std::optional<PersistentAbortPlan>> persistentAbort =
        preparePersistentAbort({eligibleStorage}, unaryBitsetStorages);
    if (failed(persistentAbort))
      return failure();

    SmallVector<Value> endCounts{eligibleStorage};
    SmallVector<Value> endBitsets;
    // An attempt younger than M remains vacuous through property negation,
    // but if the resulting cover property succeeds its pass action still
    // executes. Future counters retain the eligible/immature distinction.
    if (immatureStorage)
      endBitsets.push_back(immatureStorage);
    if (handoffStorage)
      endBitsets.push_back(handoffStorage);
    if (failed(outlineCountedEndOfSimulation(
            endCounts, endBitsets,
            /*passed=*/!persistentUnary.eventually, spelling, property)))
      return failure();

    Block *wait = unit.addBlock();
    Block *sample = unit.addBlock();
    unit.emitBranch(wait);
    unit.setCurrent(wait);
    if (failed(unit.emitEventSuspend(clock, sample)))
      return failure();
    wait->getTerminator()->setAttr(
        "resume_region",
        sim::EventRegionAttr::get(function.getContext(), monitorResumeRegion));
    unit.setCurrent(sample);
    Value attemptEnabled = queryAttemptEnabledForCoverage();
    emitEvaluationCoverageHit(attemptEnabled);

    if (failed(cancelDisabledSample(wait, unaryStateStorages)))
      return failure();
    if (failed(cancelKilledSample(unaryStateStorages)))
      return failure();

    bool savedSampleAssertionValues = sampleAssertionValues;
    sampleAssertionValues = true;
    Operation *savedSampledClock = activeSampledClock;
    activeSampledClock = clock;
    llvm::scope_exit restoreSampling([&] {
      sampleAssertionValues = savedSampleAssertionValues;
      activeSampledClock = savedSampledClock;
    });

    Value trueValue = arith::ConstantOp::create(
        builder, location, builder.getI1Type(), builder.getBoolAttr(true));
    DenseMap<Operation *, Value> predicateCache;
    DenseMap<Attribute, Value> symbolicPredicateCache;
    auto evaluatePredicate = [&](Operation *predicate) -> FailureOr<Value> {
      if (auto found = predicateCache.find(predicate);
          found != predicateCache.end())
        return found->second;
      Attribute referencedSymbol;
      if (isa<semantic::SVNamedValueExpressionOp,
              semantic::SVHierarchicalValueExpressionOp>(predicate))
        referencedSymbol = predicate->getAttr("referenced_symbol");
      // Direct references to the same static symbol observe one Preponed
      // snapshot, even when the antecedent and consequent own distinct AST
      // nodes. Share their assertion-truth conversion within this transition.
      if (referencedSymbol) {
        if (auto found = symbolicPredicateCache.find(referencedSymbol);
            found != symbolicPredicateCache.end()) {
          predicateCache[predicate] = found->second;
          return found->second;
        }
      }
      FailureOr<Value> value = unit.lowerExpression(predicate);
      if (failed(value))
        return failure();
      FailureOr<Value> result =
          unit.truthValue(*value, getSemanticLocation(predicate));
      if (failed(result))
        return failure();
      predicateCache[predicate] = *result;
      if (referencedSymbol)
        symbolicPredicateCache[referencedSymbol] = *result;
      return *result;
    };
    auto evaluateAge = [&](const FixedSequenceAge &age) -> FailureOr<Value> {
      Value result = trueValue;
      for (Operation *predicate : age.predicates) {
        FailureOr<Value> value = evaluatePredicate(predicate);
        if (failed(value))
          return failure();
        result = arith::AndIOp::create(builder, location, result, *value);
      }
      for (Operation *predicate : age.negatedPredicates) {
        FailureOr<Value> value = evaluatePredicate(predicate);
        if (failed(value))
          return failure();
        Value negated =
            arith::XOrIOp::create(builder, location, *value, trueValue);
        result = arith::AndIOp::create(builder, location, result, negated);
      }
      return result;
    };
    FailureOr<Value> truth = evaluateAge(persistentUnary.operand);
    if (failed(truth))
      return failure();

    ensureAttemptEnabled(attemptEnabled);
    Value antecedentTruth;
    if (implication) {
      FailureOr<Value> antecedent =
          evaluateAge(antecedentSequence.ages.front());
      if (failed(antecedent))
        return failure();
      antecedentTruth = *antecedent;
    }
    Value currentAttemptCount = computePersistentAttemptCount(
        attemptEnabled, antecedentTruth, handoffStorage);
    if (failed(
            abortPersistentSample(wait, *persistentAbort, currentAttemptCount)))
      return failure();

    Value one = arith::ConstantOp::create(builder, location, stateType,
                                          builder.getI64IntegerAttr(1));
    Value eligible = sim::SimRefLoadOp::create(builder, location, stateType,
                                               eligibleStorage);
    Value eligibleNow;
    if (!immatureStorage) {
      // The attempt beginning on this tick is immediately eligible.
      eligibleNow = arith::AddIOp::create(builder, location, eligible,
                                          currentAttemptCount);
    } else {
      // Preserve holes created while assertion checking is Off. A scalar
      // immature count is sufficient only when one attempt begins on every
      // clock; the age bitset keeps each enabled start's exact M-tick delay.
      Value immature = sim::SimRefLoadOp::create(builder, location, stateType,
                                                 immatureStorage);
      Value matureMask = arith::ConstantOp::create(
          builder, location, stateType,
          builder.getI64IntegerAttr(uint64_t{1}
                                    << (persistentUnary.minimum - 1)));
      Value matureBit =
          arith::AndIOp::create(builder, location, immature, matureMask);
      Value isMature = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ne, matureBit, zero);
      Value matured =
          arith::SelectOp::create(builder, location, isMature, one, zero);
      Value shifted = arith::ShLIOp::create(builder, location, immature, one);
      uint64_t queueMask =
          (uint64_t{1} << persistentUnary.minimum) - uint64_t{1};
      Value retained = arith::AndIOp::create(
          builder, location, shifted,
          arith::ConstantOp::create(builder, location, stateType,
                                    builder.getI64IntegerAttr(queueMask)));
      Value nextImmature = arith::OrIOp::create(builder, location, retained,
                                                currentAttemptCount);
      sim::SimRefStoreOp::create(builder, location, nextImmature,
                                 immatureStorage);
      eligibleNow = arith::AddIOp::create(builder, location, eligible, matured);
    }

    Value terminalCount;
    Value nextEligible;
    if (persistentUnary.eventually) {
      terminalCount =
          arith::SelectOp::create(builder, location, *truth, eligibleNow, zero);
      nextEligible =
          arith::SelectOp::create(builder, location, *truth, zero, eligibleNow);
    } else {
      terminalCount =
          arith::SelectOp::create(builder, location, *truth, zero, eligibleNow);
      nextEligible =
          arith::SelectOp::create(builder, location, *truth, eligibleNow, zero);
    }
    scheduleCount(terminalCount, persistentUnary.eventually);
    sim::SimRefStoreOp::create(builder, location, nextEligible,
                               eligibleStorage);
    cf::BranchOp::create(builder, location, wait);
    return success();
  }

  if (hasPersistentUntil) {
    sim::mark<sim::metadata::PersistentUntilMonitor>(function);
    sim::set<sim::metadata::PersistentUntilKind>(
        function,
        builder.getStringAttr(semantic::stringifySVAssertionBinaryOperator(
            persistentUntil.kind)));
    if (persistentUntil.inclusive)
      sim::mark<sim::metadata::PersistentUntilInclusive>(function);
    if (persistentUntil.strong)
      sim::mark<sim::metadata::PersistentUntilStrong>(function);
    sim::mark<sim::metadata::PersistentUntilAggregateTokens>(function);
    sim::set<sim::metadata::SvaTransitionNormalForm>(
        function, builder.getStringAttr("canonical-minimal"));
    if (implication) {
      sim::mark<sim::metadata::PersistentUntilImplication>(function);
      if (nonoverlapped)
        sim::mark<sim::metadata::PersistentUntilNonoverlapped>(function);
    }

    Value liveStorage = sim::SimRefAllocOp::create(
        builder, location, sim::RefType::get(function.getContext(), stateType),
        zero);
    SmallVector<Value> untilStateStorages{liveStorage};
    Value handoffStorage;
    if (implication && nonoverlapped) {
      handoffStorage = sim::SimRefAllocOp::create(
          builder, location,
          sim::RefType::get(function.getContext(), stateType), zero);
      sim::mark<sim::metadata::PersistentImplicationHandoff>(
          handoffStorage.getDefiningOp());
      untilStateStorages.push_back(handoffStorage);
    }
    if (failed(outlineDisableObserver(untilStateStorages)))
      return failure();
    FailureOr<std::optional<PersistentAbortPlan>> persistentAbort =
        preparePersistentAbort({liveStorage},
                               handoffStorage ? ArrayRef<Value>{handoffStorage}
                                              : ArrayRef<Value>{});
    if (failed(persistentAbort))
      return failure();
    SmallVector<Value> endCounts;
    if (persistentUntil.strong || !coverSequence)
      endCounts.push_back(liveStorage);
    if (failed(outlineCountedEndOfSimulation(
            endCounts,
            handoffStorage ? ArrayRef<Value>{handoffStorage}
                           : ArrayRef<Value>{},
            /*passed=*/!persistentUntil.strong,
            persistentUntil.strong ? "until_strong" : "until_weak", property)))
      return failure();
    Block *wait = unit.addBlock();
    Block *sample = unit.addBlock();
    unit.emitBranch(wait);
    unit.setCurrent(wait);
    if (failed(unit.emitEventSuspend(clock, sample)))
      return failure();
    wait->getTerminator()->setAttr(
        "resume_region",
        sim::EventRegionAttr::get(function.getContext(), monitorResumeRegion));
    unit.setCurrent(sample);
    Value attemptEnabled = queryAttemptEnabledForCoverage();
    emitEvaluationCoverageHit(attemptEnabled);

    if (failed(cancelDisabledSample(wait, untilStateStorages)))
      return failure();
    if (failed(cancelKilledSample(untilStateStorages)))
      return failure();

    bool savedSampleAssertionValues = sampleAssertionValues;
    sampleAssertionValues = true;
    Operation *savedSampledClock = activeSampledClock;
    activeSampledClock = clock;
    llvm::scope_exit restoreSampling([&] {
      sampleAssertionValues = savedSampleAssertionValues;
      activeSampledClock = savedSampledClock;
    });

    Value trueValue = arith::ConstantOp::create(
        builder, location, builder.getI1Type(), builder.getBoolAttr(true));
    DenseMap<Operation *, Value> predicateCache;
    DenseMap<Attribute, Value> symbolicPredicateCache;
    auto evaluateAge = [&](const FixedSequenceAge &age) -> FailureOr<Value> {
      Value result = trueValue;
      auto evaluatePredicate = [&](Operation *predicate) -> FailureOr<Value> {
        if (auto found = predicateCache.find(predicate);
            found != predicateCache.end())
          return found->second;
        Attribute referencedSymbol;
        if (isa<semantic::SVNamedValueExpressionOp,
                semantic::SVHierarchicalValueExpressionOp>(predicate))
          referencedSymbol = predicate->getAttr("referenced_symbol");
        if (referencedSymbol) {
          if (auto found = symbolicPredicateCache.find(referencedSymbol);
              found != symbolicPredicateCache.end()) {
            predicateCache[predicate] = found->second;
            return found->second;
          }
        }
        FailureOr<Value> value = unit.lowerExpression(predicate);
        if (failed(value))
          return failure();
        FailureOr<Value> truth =
            unit.truthValue(*value, getSemanticLocation(predicate));
        if (failed(truth))
          return failure();
        predicateCache[predicate] = *truth;
        if (referencedSymbol)
          symbolicPredicateCache[referencedSymbol] = *truth;
        return *truth;
      };
      for (Operation *predicate : age.predicates) {
        FailureOr<Value> truth = evaluatePredicate(predicate);
        if (failed(truth))
          return failure();
        result = arith::AndIOp::create(builder, location, result, *truth);
      }
      for (Operation *predicate : age.negatedPredicates) {
        FailureOr<Value> truth = evaluatePredicate(predicate);
        if (failed(truth))
          return failure();
        Value negated =
            arith::XOrIOp::create(builder, location, *truth, trueValue);
        result = arith::AndIOp::create(builder, location, result, negated);
      }
      return result;
    };
    auto negate = [&](Value value) {
      return arith::XOrIOp::create(builder, location, value, trueValue)
          .getResult();
    };

    ensureAttemptEnabled(attemptEnabled);
    Value antecedentTruth;
    if (implication) {
      FailureOr<Value> antecedent =
          evaluateAge(antecedentSequence.ages.front());
      if (failed(antecedent))
        return failure();
      antecedentTruth = *antecedent;
    }
    Value currentAttemptCount = computePersistentAttemptCount(
        attemptEnabled, antecedentTruth, handoffStorage);
    if (failed(
            abortPersistentSample(wait, *persistentAbort, currentAttemptCount)))
      return failure();

    FailureOr<Value> left = evaluateAge(persistentUntil.left);
    FailureOr<Value> right = evaluateAge(persistentUntil.right);
    if (failed(left) || failed(right))
      return failure();
    Value notLeft = negate(*left);
    Value notRight = negate(*right);
    Value succeeds;
    Value fails;
    Value continues;
    if (persistentUntil.inclusive) {
      // until_with requires the left property through and including the clock
      // on which the right property succeeds.
      succeeds = arith::AndIOp::create(builder, location, *left, *right);
      fails = notLeft;
      continues = arith::AndIOp::create(builder, location, *left, notRight);
    } else {
      // Plain until does not require the left property on the terminal clock.
      succeeds = *right;
      fails = arith::AndIOp::create(builder, location, notRight, notLeft);
      continues = arith::AndIOp::create(builder, location, notRight, *left);
    }

    Value live =
        sim::SimRefLoadOp::create(builder, location, stateType, liveStorage);
    Value attempts =
        arith::AddIOp::create(builder, location, live, currentAttemptCount);
    Value nextLive =
        arith::SelectOp::create(builder, location, continues, attempts, zero);
    sim::SimRefStoreOp::create(builder, location, nextLive, liveStorage);
    Value successCount =
        arith::SelectOp::create(builder, location, succeeds, attempts, zero);
    Value failureCount =
        arith::SelectOp::create(builder, location, fails, attempts, zero);
    scheduleCount(successCount, true);
    scheduleCount(failureCount, false);
    cf::BranchOp::create(builder, location, wait);
    return success();
  }

  if (hasPersistentRepetition) {
    sim::mark<sim::metadata::PersistentRepetitionMonitor>(function);
    sim::set<sim::metadata::PersistentRepetitionKind>(
        function,
        builder.getStringAttr(semantic::stringifySVSequenceRepetitionKind(
            persistentRepetition.kind)));
    sim::set<sim::metadata::PersistentRepetitionMin>(
        function, builder.getI64IntegerAttr(persistentRepetition.minimum));
    if (persistentRepetition.unbounded)
      sim::mark<sim::metadata::PersistentRepetitionUnbounded>(function);
    else
      sim::set<sim::metadata::PersistentRepetitionMax>(
          function, builder.getI64IntegerAttr(persistentRepetition.maximum));
    sim::mark<sim::metadata::PersistentRepetitionDfa>(function);
    sim::set<sim::metadata::SvaTransitionNormalForm>(
        function, builder.getStringAttr("canonical-minimal"));
    // An implication must evaluate its consequent for every successful
    // antecedent match (IEEE 1800-2017 16.12.7).  In particular, a
    // nonconsecutive repetition can keep producing endpoints on later false
    // samples after its final occurrence.  Retain that live source just as a
    // plain cover sequence retains all of its observable matches.
    bool retainEveryRepetitionEndpoint =
        (coverSequence && !firstMatch) || persistentAntecedentImplication;
    if (retainEveryRepetitionEndpoint)
      sim::mark<sim::metadata::PersistentRepetitionAllMatches>(function);
    if (implication) {
      sim::mark<sim::metadata::PersistentRepetitionImplication>(function);
      if (persistentAntecedentImplication)
        sim::mark<sim::metadata::PersistentRepetitionAntecedent>(function);
      if (nonoverlapped)
        sim::mark<sim::metadata::PersistentRepetitionNonoverlapped>(function);
    }

    struct TokenState {
      uint64_t occurrences = 0;
      bool pending = false;
      Value storage;
    };
    SmallVector<TokenState> tokenStates;
    DenseMap<std::pair<uint64_t, uint8_t>, unsigned> tokenStateIndices;
    auto addTokenState = [&](uint64_t occurrences, bool pending) {
      unsigned index = tokenStates.size();
      tokenStateIndices.try_emplace(
          std::pair<uint64_t, uint8_t>{occurrences,
                                       static_cast<uint8_t>(pending)},
          index);
      tokenStates.push_back(
          {occurrences, pending,
           sim::SimRefAllocOp::create(
               builder, location,
               sim::RefType::get(function.getContext(), stateType), zero)});
    };
    if (persistentRepetition.unbounded && persistentRepetition.hasTerminal) {
      switch (persistentRepetition.kind) {
      case semantic::SVSequenceRepetitionKind::Consecutive:
        for (uint64_t count = 0; count < persistentRepetition.minimum; ++count)
          addTokenState(count, false);
        addTokenState(persistentRepetition.minimum, true);
        break;
      case semantic::SVSequenceRepetitionKind::GoTo:
        for (uint64_t count = 0; count < persistentRepetition.minimum; ++count)
          addTokenState(count, false);
        addTokenState(persistentRepetition.minimum, false);
        addTokenState(persistentRepetition.minimum, true);
        break;
      case semantic::SVSequenceRepetitionKind::Nonconsecutive:
        for (uint64_t count = 0; count <= persistentRepetition.minimum; ++count)
          addTokenState(count, false);
        break;
      }
    } else if (!persistentRepetition.hasTerminal) {
      uint64_t stateCount = persistentRepetition.minimum;
      // Property truth and first_match consume the first endpoint. Plain
      // cover sequence instead retains the counts needed to report every
      // later legal endpoint. Nonconsecutive repetition also needs its final
      // eligible count so strictly-false trailing clocks remain observable.
      if (retainEveryRepetitionEndpoint) {
        if (persistentRepetition.kind ==
            semantic::SVSequenceRepetitionKind::GoTo)
          stateCount = persistentRepetition.unbounded
                           ? persistentRepetition.minimum
                           : persistentRepetition.maximum;
        else if (persistentRepetition.kind ==
                 semantic::SVSequenceRepetitionKind::Nonconsecutive)
          stateCount =
              (persistentRepetition.unbounded ? persistentRepetition.minimum
                                              : persistentRepetition.maximum) +
              1;
      }
      for (uint64_t count = 0; count < stateCount; ++count)
        addTokenState(count, false);
    } else if (persistentRepetition.kind ==
               semantic::SVSequenceRepetitionKind::Nonconsecutive) {
      for (uint64_t count = 0; count <= persistentRepetition.maximum; ++count)
        addTokenState(count, false);
    } else {
      for (uint64_t count = 0; count < persistentRepetition.maximum; ++count)
        addTokenState(count, false);
      for (uint64_t count = persistentRepetition.minimum;
           count <= persistentRepetition.maximum; ++count)
        addTokenState(count, true);
    }
    sim::set<sim::metadata::PersistentRepetitionStates>(
        function, builder.getI64IntegerAttr(tokenStates.size()));
    auto findTokenState = [&](uint64_t occurrences, bool pending) {
      auto found =
          tokenStateIndices.find({occurrences, static_cast<uint8_t>(pending)});
      assert(found != tokenStateIndices.end() &&
             "persistent repetition DFA destination must exist");
      return found->second;
    };

    Value prefixStateStorage;
    if (persistentRepetition.entry.ages.size() > 1)
      prefixStateStorage = sim::SimRefAllocOp::create(
          builder, location,
          sim::RefType::get(function.getContext(), stateType), zero);
    Value handoffStorage;
    if (implication && nonoverlapped && !persistentAntecedentImplication) {
      handoffStorage = sim::SimRefAllocOp::create(
          builder, location,
          sim::RefType::get(function.getContext(), stateType), zero);
      sim::mark<sim::metadata::PersistentImplicationHandoff>(
          handoffStorage.getDefiningOp());
    }
    SmallVector<Value> persistentAntecedentHandoffStorages;
    Value persistentAntecedentFinalHandoffStorage;
    if (persistentAntecedentImplication && nonoverlapped) {
      sim::set<sim::metadata::PersistentAntecedentHandoffStates>(
          function, builder.getI64IntegerAttr(tokenStates.size() + 1));
      persistentAntecedentHandoffStorages.reserve(tokenStates.size());
      for ([[maybe_unused]] const TokenState &state : tokenStates) {
        Value storage = sim::SimRefAllocOp::create(
            builder, location,
            sim::RefType::get(function.getContext(), stateType), zero);
        sim::mark<sim::metadata::PersistentAntecedentHandoff>(
            storage.getDefiningOp());
        persistentAntecedentHandoffStorages.push_back(storage);
      }
      persistentAntecedentFinalHandoffStorage = sim::SimRefAllocOp::create(
          builder, location,
          sim::RefType::get(function.getContext(), stateType), zero);
      sim::mark<sim::metadata::PersistentAntecedentFinalHandoff>(
          persistentAntecedentFinalHandoffStorage.getDefiningOp());
    }

    SmallVector<Value> repetitionStateStorages;
    for (const TokenState &state : tokenStates)
      repetitionStateStorages.push_back(state.storage);
    if (prefixStateStorage)
      repetitionStateStorages.push_back(prefixStateStorage);
    if (handoffStorage)
      repetitionStateStorages.push_back(handoffStorage);
    llvm::append_range(repetitionStateStorages,
                       persistentAntecedentHandoffStorages);
    if (persistentAntecedentFinalHandoffStorage)
      repetitionStateStorages.push_back(
          persistentAntecedentFinalHandoffStorage);
    if (failed(outlineDisableObserver(repetitionStateStorages)))
      return failure();

    SmallVector<Value> abortCounts;
    for (const TokenState &state : tokenStates)
      abortCounts.push_back(state.storage);
    SmallVector<Value> abortBitsets;
    if (prefixStateStorage)
      abortBitsets.push_back(prefixStateStorage);
    if (handoffStorage)
      abortBitsets.push_back(handoffStorage);
    llvm::append_range(abortCounts, persistentAntecedentHandoffStorages);
    if (persistentAntecedentFinalHandoffStorage)
      abortCounts.push_back(persistentAntecedentFinalHandoffStorage);
    FailureOr<std::optional<PersistentAbortPlan>> persistentAbort =
        preparePersistentAbort(abortCounts, abortBitsets);
    if (failed(persistentAbort))
      return failure();

    bool weakCompletion = usesWeakSequenceCompletion();
    SmallVector<Value> endCounts;
    SmallVector<Value> endBitsets;
    if (!weakCompletion || !coverSequence) {
      for (const TokenState &state : tokenStates)
        endCounts.push_back(state.storage);
      if (prefixStateStorage)
        endBitsets.push_back(prefixStateStorage);
      if (handoffStorage)
        endBitsets.push_back(handoffStorage);
      llvm::append_range(endCounts, persistentAntecedentHandoffStorages);
      if (persistentAntecedentFinalHandoffStorage)
        endCounts.push_back(persistentAntecedentFinalHandoffStorage);
    }
    StringRef completionTag =
        weakCompletion ? "repetition_weak" : "repetition_strong";
    if (failed(outlineCountedEndOfSimulation(endCounts, endBitsets,
                                             weakCompletion, completionTag,
                                             sequenceCompletionSource)))
      return failure();

    Block *wait = unit.addBlock();
    Block *sample = unit.addBlock();
    unit.emitBranch(wait);
    unit.setCurrent(wait);
    if (failed(unit.emitEventSuspend(clock, sample)))
      return failure();
    wait->getTerminator()->setAttr(
        "resume_region",
        sim::EventRegionAttr::get(function.getContext(), monitorResumeRegion));
    unit.setCurrent(sample);
    Value attemptEnabled = queryAttemptEnabledForCoverage();
    emitEvaluationCoverageHit(attemptEnabled);

    if (failed(cancelDisabledSample(wait, repetitionStateStorages)))
      return failure();
    if (failed(cancelKilledSample(repetitionStateStorages)))
      return failure();

    bool savedSampleAssertionValues = sampleAssertionValues;
    sampleAssertionValues = true;
    Operation *savedSampledClock = activeSampledClock;
    activeSampledClock = clock;
    llvm::scope_exit restoreSampling([&] {
      sampleAssertionValues = savedSampleAssertionValues;
      activeSampledClock = savedSampledClock;
    });

    Value falseValue = arith::ConstantOp::create(
        builder, location, builder.getI1Type(), builder.getBoolAttr(false));
    Value trueValue = arith::ConstantOp::create(
        builder, location, builder.getI1Type(), builder.getBoolAttr(true));
    Value one = arith::ConstantOp::create(builder, location, stateType,
                                          builder.getI64IntegerAttr(1));
    DenseMap<Operation *, Value> predicateCache;
    DenseMap<Operation *, Value> predicateValueCache;
    DenseMap<Attribute, Value> symbolicPredicateCache;
    DenseMap<Attribute, Value> symbolicPredicateValueCache;
    auto evaluatePredicate = [&](Operation *predicate) -> FailureOr<Value> {
      if (auto found = predicateCache.find(predicate);
          found != predicateCache.end())
        return found->second;
      Attribute referencedSymbol;
      if (isa<semantic::SVNamedValueExpressionOp,
              semantic::SVHierarchicalValueExpressionOp>(predicate))
        referencedSymbol = predicate->getAttr("referenced_symbol");
      if (referencedSymbol) {
        if (auto found = symbolicPredicateCache.find(referencedSymbol);
            found != symbolicPredicateCache.end()) {
          predicateCache[predicate] = found->second;
          predicateValueCache[predicate] =
              symbolicPredicateValueCache.lookup(referencedSymbol);
          return found->second;
        }
      }
      FailureOr<Value> value = unit.lowerExpression(predicate);
      if (failed(value))
        return failure();
      FailureOr<Value> truth =
          unit.truthValue(*value, getSemanticLocation(predicate));
      if (failed(truth))
        return failure();
      predicateCache[predicate] = *truth;
      predicateValueCache[predicate] = *value;
      if (referencedSymbol) {
        symbolicPredicateCache[referencedSymbol] = *truth;
        symbolicPredicateValueCache[referencedSymbol] = *value;
      }
      return *truth;
    };
    auto evaluateAge = [&](const FixedSequenceAge &age) -> FailureOr<Value> {
      Value result = trueValue;
      for (Operation *predicate : age.predicates) {
        FailureOr<Value> truth = evaluatePredicate(predicate);
        if (failed(truth))
          return failure();
        result = arith::AndIOp::create(builder, location, result, *truth);
      }
      for (Operation *predicate : age.negatedPredicates) {
        FailureOr<Value> truth = evaluatePredicate(predicate);
        if (failed(truth))
          return failure();
        Value negated =
            arith::XOrIOp::create(builder, location, *truth, trueValue);
        result = arith::AndIOp::create(builder, location, result, negated);
      }
      return result;
    };
    auto negate = [&](Value value) {
      return arith::XOrIOp::create(builder, location, value, trueValue)
          .getResult();
    };
    auto evaluateStrictFalse =
        [&](const FixedSequenceAge &age) -> FailureOr<Value> {
      assert(age.predicates.size() + age.negatedPredicates.size() == 1 &&
             "persistent repetition term must be one Boolean literal");
      if (!age.negatedPredicates.empty())
        return evaluatePredicate(age.negatedPredicates.front());

      Operation *predicate = age.predicates.front();
      FailureOr<Value> truth = evaluatePredicate(predicate);
      if (failed(truth))
        return failure();
      Value value = predicateValueCache.lookup(predicate);
      FailureOr<Value> scalar =
          unit.toPackedScalar(value, getSemanticLocation(predicate));
      if (failed(scalar))
        return failure();
      if (auto logic = dyn_cast<sim::LogicType>((*scalar).getType())) {
        IntegerType bits = builder.getIntegerType(logic.getWidth());
        Value zeroLogic = sim::SimLogicConstantOp::create(
            builder, location, logic, builder.getIntegerAttr(bits, 0),
            builder.getIntegerAttr(bits, 0));
        return sim::SimLogicCompareOp::create(
                   builder, location, builder.getI1Type(),
                   sim::CompareKind::CaseEq, *scalar, zeroLogic)
            .getResult();
      }
      return negate(*truth);
    };
    auto selectCount = [&](Value condition, Value count) {
      return arith::SelectOp::create(builder, location, condition, count, zero)
          .getResult();
    };
    auto addCount = [&](Value &target, Value count) {
      target = arith::AddIOp::create(builder, location, target, count);
    };

    ensureAttemptEnabled(attemptEnabled);
    Value antecedentTruth;
    if (implication && !persistentAntecedentImplication) {
      FailureOr<Value> antecedent =
          evaluateAge(antecedentSequence.ages.front());
      if (failed(antecedent))
        return failure();
      antecedentTruth = *antecedent;
    }
    Value currentAttemptCount = computePersistentAttemptCount(
        attemptEnabled, antecedentTruth,
        persistentAntecedentImplication ? Value{} : handoffStorage);
    if (failed(
            abortPersistentSample(wait, *persistentAbort, currentAttemptCount)))
      return failure();
    Value currentAttemptActive = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::ne, currentAttemptCount, zero);

    Value prefixState =
        prefixStateStorage
            ? sim::SimRefLoadOp::create(builder, location, stateType,
                                        prefixStateStorage)
                  .getResult()
            : zero;
    Value nextPrefixState = zero;
    Value entryCount = zero;
    Value failureCount = zero;
    for (uint64_t age = 1; age < persistentRepetition.entry.ages.size();
         ++age) {
      Value mask = arith::ConstantOp::create(
          builder, location, stateType,
          builder.getI64IntegerAttr(uint64_t{1} << age));
      Value activeBits =
          arith::AndIOp::create(builder, location, prefixState, mask);
      Value active = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ne, activeBits, zero);
      FailureOr<Value> matches =
          evaluateAge(persistentRepetition.entry.ages[age]);
      if (failed(matches))
        return failure();
      Value advances =
          arith::AndIOp::create(builder, location, active, *matches);
      Value fails =
          arith::AndIOp::create(builder, location, active, negate(*matches));
      addCount(failureCount, selectCount(fails, one));
      if (age + 1 == persistentRepetition.entry.ages.size()) {
        addCount(entryCount, selectCount(advances, one));
      } else {
        Value nextMask = arith::ConstantOp::create(
            builder, location, stateType,
            builder.getI64IntegerAttr(uint64_t{1} << (age + 1)));
        nextPrefixState = arith::OrIOp::create(
            builder, location, nextPrefixState,
            arith::SelectOp::create(builder, location, advances, nextMask,
                                    zero));
      }
    }
    FailureOr<Value> starts =
        evaluateAge(persistentRepetition.entry.ages.front());
    if (failed(starts))
      return failure();
    Value activeStart =
        arith::AndIOp::create(builder, location, *starts, currentAttemptActive);
    Value failedStart = arith::AndIOp::create(
        builder, location, negate(*starts), currentAttemptActive);
    addCount(failureCount, selectCount(failedStart, one));
    if (persistentRepetition.entry.ages.size() == 1) {
      addCount(entryCount, selectCount(activeStart, one));
    } else {
      Value nextMask = arith::ConstantOp::create(builder, location, stateType,
                                                 builder.getI64IntegerAttr(2));
      nextPrefixState = arith::OrIOp::create(
          builder, location, nextPrefixState,
          arith::SelectOp::create(builder, location, activeStart, nextMask,
                                  zero));
    }
    if (prefixStateStorage)
      sim::SimRefStoreOp::create(builder, location, nextPrefixState,
                                 prefixStateStorage);

    SmallVector<Value> amounts;
    SmallVector<Value> nextAmounts(tokenStates.size(), zero);
    amounts.reserve(tokenStates.size());
    for (const TokenState &state : tokenStates)
      amounts.push_back(sim::SimRefLoadOp::create(builder, location, stateType,
                                                  state.storage));
    bool entryPending = persistentRepetition.minimum == 0 &&
                        persistentRepetition.hasTerminal &&
                        persistentRepetition.kind !=
                            semantic::SVSequenceRepetitionKind::Nonconsecutive;
    addCount(amounts[findTokenState(0, entryPending)], entryCount);

    FailureOr<Value> repeated = evaluateAge(persistentRepetition.term);
    if (failed(repeated))
      return failure();
    Value notRepeated = negate(*repeated);
    Value repeatedUnknown = falseValue;
    if (persistentRepetition.kind !=
        semantic::SVSequenceRepetitionKind::Consecutive) {
      // The derived goto/nonconsecutive gap is !term[*0:$]. Unlike ordinary
      // sequence non-match, X/Z does not satisfy that logical negation: only
      // a known zero may wait, while an unknown value kills the trace.
      FailureOr<Value> strictFalse =
          evaluateStrictFalse(persistentRepetition.term);
      if (failed(strictFalse))
        return failure();
      notRepeated = *strictFalse;
      Value repeatedKnown =
          arith::OrIOp::create(builder, location, *repeated, notRepeated);
      repeatedUnknown = negate(repeatedKnown);
    }
    Value terminal = trueValue;
    Value notTerminal = falseValue;
    if (persistentRepetition.hasTerminal) {
      FailureOr<Value> evaluated = evaluateAge(persistentRepetition.terminal);
      if (failed(evaluated))
        return failure();
      terminal = *evaluated;
      notTerminal = negate(terminal);
    }

    Value successCount = zero;
    Value implicationFailureCount = zero;
    Value persistentConsequentTruth;
    Value persistentConsequentFailure;
    if (persistentAntecedentImplication) {
      FailureOr<Value> consequent = evaluateAge(persistentAntecedentConsequent);
      if (failed(consequent))
        return failure();
      persistentConsequentTruth = *consequent;
      persistentConsequentFailure = negate(*consequent);
    }
    auto route = [&](unsigned destination, Value amount, Value condition) {
      addCount(nextAmounts[destination], selectCount(condition, amount));
    };
    auto succeed = [&](Value amount, Value condition) {
      addCount(successCount, selectCount(condition, amount));
    };
    auto fail = [&](Value amount, Value condition) {
      addCount(failureCount, selectCount(condition, amount));
    };

    SmallVector<Value> nextPersistentAntecedentHandoffs(
        persistentAntecedentHandoffStorages.size(), zero);
    Value nextPersistentAntecedentFinalHandoff = zero;
    if (persistentAntecedentImplication && nonoverlapped) {
      for (auto [index, storage] :
           llvm::enumerate(persistentAntecedentHandoffStorages)) {
        Value pending =
            sim::SimRefLoadOp::create(builder, location, stateType, storage);
        addCount(implicationFailureCount,
                 selectCount(persistentConsequentFailure, pending));
        addCount(amounts[index],
                 selectCount(persistentConsequentTruth, pending));
      }
      Value pendingFinal =
          sim::SimRefLoadOp::create(builder, location, stateType,
                                    persistentAntecedentFinalHandoffStorage);
      addCount(implicationFailureCount,
               selectCount(persistentConsequentFailure, pendingFinal));
      addCount(successCount,
               selectCount(persistentConsequentTruth, pendingFinal));
    }
    auto routePersistentAntecedentEndpoint =
        [&](unsigned destination, Value amount, Value condition) {
          if (nonoverlapped) {
            addCount(nextPersistentAntecedentHandoffs[destination],
                     selectCount(condition, amount));
            return;
          }
          Value passed = arith::AndIOp::create(builder, location, condition,
                                               persistentConsequentTruth);
          Value failed = arith::AndIOp::create(builder, location, condition,
                                               persistentConsequentFailure);
          route(destination, amount, passed);
          addCount(implicationFailureCount, selectCount(failed, amount));
        };
    auto finishPersistentAntecedentEndpoint = [&](Value amount,
                                                  Value condition) {
      if (nonoverlapped) {
        addCount(nextPersistentAntecedentFinalHandoff,
                 selectCount(condition, amount));
        return;
      }
      Value passed = arith::AndIOp::create(builder, location, condition,
                                           persistentConsequentTruth);
      Value failed = arith::AndIOp::create(builder, location, condition,
                                           persistentConsequentFailure);
      succeed(amount, passed);
      addCount(implicationFailureCount, selectCount(failed, amount));
    };

    for (auto [index, state] : llvm::enumerate(tokenStates)) {
      Value amount = amounts[index];
      if (!persistentRepetition.hasTerminal) {
        if (persistentAntecedentImplication) {
          if (persistentRepetition.kind ==
              semantic::SVSequenceRepetitionKind::GoTo) {
            uint64_t nextCount = state.occurrences + 1;
            bool endpoint = nextCount >= persistentRepetition.minimum;
            if (persistentRepetition.unbounded)
              nextCount = std::min(nextCount, persistentRepetition.minimum - 1);
            bool continues = persistentRepetition.unbounded ||
                             nextCount < persistentRepetition.maximum;
            if (endpoint) {
              if (continues)
                routePersistentAntecedentEndpoint(
                    findTokenState(nextCount, false), amount, *repeated);
              else
                finishPersistentAntecedentEndpoint(amount, *repeated);
            } else {
              route(findTokenState(nextCount, false), amount, *repeated);
            }
            route(index, amount, notRepeated);
            fail(amount, repeatedUnknown);
            continue;
          }

          // A nonconsecutive endpoint is produced by the occurrence that
          // reaches the admitted range and by every later strictly-false
          // sample.  A failed consequent consumes that assertion attempt;
          // only a successful endpoint may remain eligible for a later match.
          bool atMaximum = !persistentRepetition.unbounded &&
                           state.occurrences == persistentRepetition.maximum;
          if (atMaximum) {
            fail(amount, *repeated);
          } else {
            uint64_t nextCount = state.occurrences + 1;
            if (persistentRepetition.unbounded)
              nextCount = std::min(nextCount, persistentRepetition.minimum);
            if (nextCount >= persistentRepetition.minimum)
              routePersistentAntecedentEndpoint(
                  findTokenState(nextCount, false), amount, *repeated);
            else
              route(findTokenState(nextCount, false), amount, *repeated);
          }
          if (state.occurrences >= persistentRepetition.minimum)
            routePersistentAntecedentEndpoint(index, amount, notRepeated);
          else
            route(index, amount, notRepeated);
          fail(amount, repeatedUnknown);
          continue;
        }
        if (retainEveryRepetitionEndpoint &&
            persistentRepetition.kind !=
                semantic::SVSequenceRepetitionKind::Consecutive) {
          // Goto endpoints occur only on the repeated term. A finite upper
          // bound therefore consumes the source at its last endpoint; an
          // unbounded range saturates the state immediately before it.
          if (persistentRepetition.kind ==
              semantic::SVSequenceRepetitionKind::GoTo) {
            uint64_t nextCount = state.occurrences + 1;
            if (nextCount >= persistentRepetition.minimum)
              succeed(amount, *repeated);
            if (persistentRepetition.unbounded)
              nextCount = std::min(nextCount, persistentRepetition.minimum - 1);
            if (persistentRepetition.unbounded ||
                nextCount < persistentRepetition.maximum)
              route(findTokenState(nextCount, false), amount, *repeated);
            route(index, amount, notRepeated);
            fail(amount, repeatedUnknown);
            continue;
          }

          // Nonconsecutive repetition may also end on any strictly-false
          // trailing clock. Preserve that eligible count, but let a true
          // operand beyond a finite maximum terminate the source.
          bool atMaximum = !persistentRepetition.unbounded &&
                           state.occurrences == persistentRepetition.maximum;
          if (atMaximum)
            fail(amount, *repeated);
          else {
            uint64_t nextCount = state.occurrences + 1;
            if (persistentRepetition.unbounded)
              nextCount = std::min(nextCount, persistentRepetition.minimum);
            if (nextCount >= persistentRepetition.minimum)
              succeed(amount, *repeated);
            route(findTokenState(nextCount, false), amount, *repeated);
          }
          if (state.occurrences >= persistentRepetition.minimum)
            succeed(amount, notRepeated);
          route(index, amount, notRepeated);
          fail(amount, repeatedUnknown);
          continue;
        }
        if (state.occurrences + 1 >= persistentRepetition.minimum) {
          succeed(amount, *repeated);
          if (retainEveryRepetitionEndpoint)
            route(index, amount, *repeated);
        } else {
          route(findTokenState(state.occurrences + 1, false), amount,
                *repeated);
        }
        if (persistentRepetition.kind ==
            semantic::SVSequenceRepetitionKind::Consecutive)
          fail(amount, notRepeated);
        else {
          route(index, amount, notRepeated);
          fail(amount, repeatedUnknown);
        }
        continue;
      }

      if (persistentRepetition.unbounded) {
        switch (persistentRepetition.kind) {
        case semantic::SVSequenceRepetitionKind::Consecutive: {
          if (!state.pending) {
            uint64_t nextCount = state.occurrences + 1;
            route(findTokenState(nextCount,
                                 nextCount >= persistentRepetition.minimum),
                  amount, *repeated);
            fail(amount, notRepeated);
            break;
          }
          succeed(amount, terminal);
          Value remaining =
              retainEveryRepetitionEndpoint ? trueValue : notTerminal;
          Value continues =
              arith::AndIOp::create(builder, location, remaining, *repeated);
          Value stops =
              arith::AndIOp::create(builder, location, remaining, notRepeated);
          route(index, amount, continues);
          fail(amount, stops);
          break;
        }
        case semantic::SVSequenceRepetitionKind::GoTo: {
          if (state.pending) {
            succeed(amount, terminal);
            Value remaining =
                retainEveryRepetitionEndpoint ? trueValue : notTerminal;
            Value consumes =
                arith::AndIOp::create(builder, location, remaining, *repeated);
            Value waits = arith::AndIOp::create(builder, location, remaining,
                                                notRepeated);
            Value unknown = arith::AndIOp::create(builder, location, remaining,
                                                  repeatedUnknown);
            route(index, amount, consumes);
            route(findTokenState(persistentRepetition.minimum, false), amount,
                  waits);
            fail(amount, unknown);
            break;
          }
          uint64_t nextCount =
              std::min(state.occurrences + 1, persistentRepetition.minimum);
          route(findTokenState(nextCount,
                               nextCount >= persistentRepetition.minimum),
                amount, *repeated);
          route(index, amount, notRepeated);
          fail(amount, repeatedUnknown);
          break;
        }
        case semantic::SVSequenceRepetitionKind::Nonconsecutive: {
          if (state.occurrences >= persistentRepetition.minimum) {
            succeed(amount, terminal);
            Value remaining =
                retainEveryRepetitionEndpoint ? trueValue : notTerminal;
            Value remainsKnown = arith::AndIOp::create(
                builder, location, remaining,
                arith::OrIOp::create(builder, location, *repeated,
                                     notRepeated));
            Value unknown = arith::AndIOp::create(builder, location, remaining,
                                                  repeatedUnknown);
            route(index, amount, remainsKnown);
            fail(amount, unknown);
            break;
          }
          route(findTokenState(state.occurrences + 1, false), amount,
                *repeated);
          route(index, amount, notRepeated);
          fail(amount, repeatedUnknown);
          break;
        }
        }
        continue;
      }

      if (persistentRepetition.kind ==
          semantic::SVSequenceRepetitionKind::Nonconsecutive) {
        Value remaining = trueValue;
        if (state.occurrences >= persistentRepetition.minimum) {
          succeed(amount, terminal);
          if (!retainEveryRepetitionEndpoint)
            remaining = notTerminal;
        }
        Value consumes =
            arith::AndIOp::create(builder, location, remaining, *repeated);
        Value waits =
            arith::AndIOp::create(builder, location, remaining, notRepeated);
        Value unknown = arith::AndIOp::create(builder, location, remaining,
                                              repeatedUnknown);
        if (state.occurrences == persistentRepetition.maximum)
          fail(amount, consumes);
        else
          route(findTokenState(state.occurrences + 1, false), amount, consumes);
        route(index, amount, waits);
        fail(amount, unknown);
        continue;
      }

      if (!state.pending) {
        uint64_t nextCount = state.occurrences + 1;
        bool nextPending = nextCount >= persistentRepetition.minimum;
        route(findTokenState(nextCount, nextPending), amount, *repeated);
        route(index, amount, notRepeated);
        fail(amount, repeatedUnknown);
        continue;
      }

      succeed(amount, terminal);
      if (state.occurrences == persistentRepetition.maximum) {
        fail(amount, notTerminal);
        continue;
      }
      Value remaining = retainEveryRepetitionEndpoint ? trueValue : notTerminal;
      Value consumes =
          arith::AndIOp::create(builder, location, remaining, *repeated);
      Value waits =
          arith::AndIOp::create(builder, location, remaining, notRepeated);
      Value unknown =
          arith::AndIOp::create(builder, location, remaining, repeatedUnknown);
      route(findTokenState(state.occurrences + 1, true), amount, consumes);
      route(findTokenState(state.occurrences, false), amount, waits);
      fail(amount, unknown);
    }

    for (auto [state, nextAmount] : llvm::zip_equal(tokenStates, nextAmounts))
      sim::SimRefStoreOp::create(builder, location, nextAmount, state.storage);
    for (auto [storage, nextAmount] :
         llvm::zip_equal(persistentAntecedentHandoffStorages,
                         nextPersistentAntecedentHandoffs))
      sim::SimRefStoreOp::create(builder, location, nextAmount, storage);
    if (persistentAntecedentFinalHandoffStorage)
      sim::SimRefStoreOp::create(builder, location,
                                 nextPersistentAntecedentFinalHandoff,
                                 persistentAntecedentFinalHandoffStorage);

    if (persistentAntecedentImplication) {
      scheduleCount(successCount, true);
      scheduleCount(failureCount, true);
      scheduleCount(implicationFailureCount, false);
    } else {
      scheduleCount(successCount, true);
      scheduleCount(failureCount, false);
    }
    cf::BranchOp::create(builder, location, wait);
    return success();
  }

  llvm::StringMap<Value> enclosingValues, enclosingLValues;
  if (localMonitor) {
    enclosingValues = values;
    enclosingLValues = lvalues;
  }
  llvm::scope_exit restoreBindings([&] {
    if (localMonitor) {
      values = std::move(enclosingValues);
      lvalues = std::move(enclosingLValues);
    }
  });

  if (multiClockAttempt) {
    if (localMonitor && failed(prepareAssertionLocals()))
      return failure();
    llvm::SaveAndRestore<bool> conditional(conditionalAssertionEvaluation,
                                           conditionalAssertionEvaluation ||
                                               localMonitor);
    function->setAttr("home_region",
                      sim::EventRegionAttr::get(function.getContext(),
                                                sim::EventRegion::Observed));
    function->setAttr(
        "domain", sim::ExecutionDomainAttr::get(function.getContext(),
                                                sim::ExecutionDomain::Design));
    sim::mark<sim::metadata::MulticlockSequenceCoordinator>(function);

    // Freeze one structurally distinct inventory of direct clocks. Dynamic
    // virtual-interface receivers remain distinct descriptors here even when
    // two receivers happen to alias at runtime; if they resolve to the same
    // signal, one publication correctly contributes both frozen clock bits.
    SmallVector<Operation *, 8> clocks;
    auto clockIndex = [&](Operation *candidate) {
      for (auto [index, existing] : llvm::enumerate(clocks))
        if (areEquivalentDirectClocks(existing, candidate))
          return static_cast<unsigned>(index);
      clocks.push_back(candidate);
      return static_cast<unsigned>(clocks.size() - 1);
    };
    unsigned sourceClockIndex = clockIndex(clock);
    SmallVector<unsigned, 8> stageClockIndices;
    for (const MultiClockSequenceStage &stage : multiClockSequence.stages)
      stageClockIndices.push_back(clockIndex(stage.clock));
    if (clocks.size() > 64)
      return emitError(getSemanticLocation(property))
                 << "multi-clock occurrence coordinators support at most 64 "
                    "distinct frozen clocks",
             failure();

    SmallVector<Value, 8> clockHandles;
    SmallVector<Value, 8> conditionHandles;
    SmallVector<int32_t, 8> edges;
    SmallVector<int32_t, 8> conditionIndices;
    SmallVector<Operation *, 8> postConditions;
    for (Operation *clockOperation : clocks) {
      auto event = dyn_cast<semantic::SVSignalEventControlOp>(clockOperation);
      SmallVector<Operation *> children = getChildren(event);
      size_t expectedChildren = event.getHasIff() ? 2 : 1;
      if (children.size() != expectedChildren)
        return emitError(getSemanticLocation(clockOperation))
                   << "malformed frozen multi-clock event inventory",
               failure();
      Operation *primaryExpression = children.front();
      bool virtualClockingBlockEvent =
          primaryExpression->hasAttr("virtual_interface_clocking_block_event");
      bool declaredClockingIff =
          primaryExpression->hasAttr(clockingEventHasIffAttrName) ||
          primaryExpression->hasAttr("virtual_interface_clock_event_has_iff");
      bool monitoredClockingEvent =
          primaryExpression->hasAttr(clockingEventMonitorRequiredAttrName) ||
          primaryExpression->hasAttr(clockingEventListAttrName) ||
          primaryExpression->hasAttr("virtual_interface_clock_event_monitor") ||
          primaryExpression->hasAttr("virtual_interface_clock_event_list");
      if (monitoredClockingEvent)
        return emitError(getSemanticLocation(clockOperation))
                   << "multi-clock occurrence coordination requires direct "
                      "clock handles; event-list descriptors remain "
                      "unsupported",
               failure();

      FailureOr<Value> handle = failure();
      Operation *handleExpression = primaryExpression;
      Operation *postCondition = nullptr;
      if (virtualClockingBlockEvent) {
        auto access =
            dyn_cast<semantic::SVMemberAccessExpressionOp>(primaryExpression);
        SmallVector<Operation *> accessChildren =
            access ? getChildren(access) : SmallVector<Operation *>{};
        size_t expectedAccessChildren = declaredClockingIff ? 3 : 1;
        if (!access || accessChildren.size() != expectedAccessChildren)
          return emitError(getSemanticLocation(primaryExpression))
                     << "virtual multi-clock event has no frozen receiver, "
                        "clock, and iff inventory",
                 failure();
        FailureOr<Value> receiver =
            unit.lowerExpression(accessChildren.front());
        if (failed(receiver))
          return failure();
        handle = unit.lowerVirtualInterfaceClock(access, *receiver);
        if (declaredClockingIff)
          postCondition = accessChildren[2];
      } else if (declaredClockingIff) {
        SmallVector<Operation *> clockingChildren =
            getChildren(primaryExpression);
        if (clockingChildren.size() != 2)
          return emitError(getSemanticLocation(primaryExpression))
                     << "clocking-block event with iff has no frozen clock "
                        "and condition expressions",
                 failure();
        handleExpression = clockingChildren.front();
        postCondition = clockingChildren.back();
        handle = unit.lowerExpression(handleExpression, true);
      } else {
        handle = unit.lowerExpression(primaryExpression, true);
      }
      if (failed(handle))
        return failure();
      if (isa<sim::DriverType>((*handle).getType()))
        if (auto path =
                handleExpression->getAttrOfType<StringAttr>("referenced_path"))
          if (Value net = values.lookup(path.getValue());
              net && isa<sim::NetType>(net.getType()))
            handle = net;
      if (!isa<sim::RefType, sim::NetType, sim::DriverType>(
              (*handle).getType()))
        return emitError(getSemanticLocation(primaryExpression))
                   << "multi-clock occurrence primary is not a direct signal "
                      "handle",
               failure();
      clockHandles.push_back(*handle);

      sim::EdgeKind edge = static_cast<sim::EdgeKind>(event.getEdgeKind());
      if (auto clockingEdge =
              primaryExpression->getAttrOfType<semantic::EdgeKindAttr>(
                  "virtual_interface_clock_event_edge"))
        edge = static_cast<sim::EdgeKind>(clockingEdge.getValue());
      else if (auto clockingEdge =
                   primaryExpression->getAttrOfType<semantic::EdgeKindAttr>(
                       clockingEventEdgeAttrName))
        edge = static_cast<sim::EdgeKind>(clockingEdge.getValue());
      edges.push_back(static_cast<int32_t>(edge));

      if (!event.getHasIff() || postCondition) {
        conditionIndices.push_back(-1);
        postConditions.push_back(postCondition);
        continue;
      }
      if (!isAddressableExpression(children.back()) ||
          !unit.hasWatchableSignalHandle(children.back())) {
        conditionIndices.push_back(-1);
        postConditions.push_back(children.back());
        continue;
      }
      FailureOr<Value> condition = unit.lowerExpression(children.back(), true);
      if (failed(condition))
        return failure();
      if (isa<sim::RefType, sim::NetType, sim::DriverType>(
              (*condition).getType())) {
        conditionIndices.push_back(conditionHandles.size());
        conditionHandles.push_back(*condition);
        postConditions.push_back(nullptr);
      } else {
        conditionIndices.push_back(-1);
        postConditions.push_back(children.back());
      }
    }

    auto nodeAttr = op->getAttrOfType<IntegerAttr>("node_id");
    uint64_t node = nodeAttr ? nodeAttr.getValue().getZExtValue() : 0;
    uint64_t stableSite = stableCodeUnitID(
        (function.getSymName() + ".$clock_occurrence." + Twine(node)).str());
    uint32_t occurrenceSite = static_cast<uint32_t>(stableSite);
    if (occurrenceSite == 0)
      occurrenceSite = 1;

    // Persistent state is one count per ##1 destination, independent of the
    // number of source occurrences. ##0 chains are evaluated directly against
    // one finalized mask and therefore allocate no state of their own.
    size_t linearStageCount = multiClockSequence.terminalConjunction.value_or(
        multiClockSequence.stages.size());
    auto pendingCount = [&]() -> Value {
      return sim::SimRefAllocOp::create(
          builder, location,
          sim::RefType::get(function.getContext(), stateType), zero);
    };
    SmallVector<Value, 8> tokenStorages(multiClockSequence.stages.size());
    for (size_t index = 0; index < linearStageCount; ++index)
      if (multiClockSequence.stages[index].delay != 0)
        tokenStorages[index] = pendingCount();
    constexpr unsigned conjunctionOperands = 2;
    constexpr unsigned bothConjuncts = (1u << conjunctionOperands) - 1;
    SmallVector<Value, bothConjuncts> conjunctionCounts;
    if (multiClockSequence.terminalConjunction)
      for (unsigned waiting = 1; waiting <= bothConjuncts; ++waiting)
        conjunctionCounts.push_back(pendingCount());

    SmallVector<SmallVector<Value>> payloadQueues;
    SmallVector<Value> allQueues;
    Value localSuccess, localFailure;
    if (localMonitor) {
      payloadQueues.resize(tokenStorages.size());
      for (auto [index, storage] : llvm::enumerate(tokenStorages)) {
        if (!storage)
          continue;
        for (const LocalState &local : locals) {
          FailureOr<ContainerElementDescriptor> descriptor =
              describeContainerElement(local.type, location);
          if (failed(descriptor))
            return failure();
          Value queue = sim::SimContainerCreateOp::create(
              builder, location,
              sim::QueueType::get(builder.getContext(), local.type, 0), zero,
              descriptor->typeID, descriptor->kind, descriptor->flags,
              descriptor->valueSize, descriptor->alignment,
              descriptor->bitWidth,
              builder.getDenseI64ArrayAttr(descriptor->traceOffsets),
              builder.getDenseI32ArrayAttr(descriptor->traceKinds),
              sim::ContainerKind::Queue, UINT64_MAX);
          payloadQueues[index].push_back(queue);
          allQueues.push_back(queue);
        }
      }
      auto type = sim::RefType::get(builder.getContext(), stateType);
      localSuccess = sim::SimRefAllocOp::create(builder, location, type, zero);
      localFailure = sim::SimRefAllocOp::create(builder, location, type, zero);
    }

    // Every ##1 storage is an exact count of still-pending attempts. Complete
    // those attempts in the Final phase with the same directive defaults as
    // the existing aggregate monitors: sequence properties are weak for
    // assert/assume and strong for cover-property/restrict unless explicitly
    // qualified. A weak cover-sequence has separate per-match accounting and
    // intentionally remains outside this executable slice.
    bool weakCompletion = usesWeakSequenceCompletion();
    // A pending antecedent completes vacuously.
    SmallVector<Value> endCounts;
    if (!weakCompletion || !coverSequence)
      for (auto [storage, stage] :
           llvm::zip_equal(tokenStorages, multiClockSequence.stages))
        if (storage && !stage.antecedent)
          endCounts.push_back(storage);
    llvm::append_range(endCounts, conjunctionCounts);
    StringRef completionTag =
        weakCompletion ? "multiclock_weak" : "multiclock_strong";
    if (failed(outlineCountedEndOfSimulation(
            endCounts, {}, weakCompletion, completionTag,
            sequenceCompletionSource ? sequenceCompletionSource : property)))
      return failure();

    Block *wait = unit.addBlock();
    Block *drain = unit.addBlock();
    Block *process = unit.addBlock();
    unit.emitBranch(wait);
    unit.setCurrent(wait);
    SmallVector<Value> waitValues(clockHandles.begin(), clockHandles.end());
    llvm::append_range(waitValues, conditionHandles);
    sim::SimSuspendClockSetOp::create(
        builder, location, waitValues,
        builder.getI32IntegerAttr(conditionHandles.size()),
        builder.getDenseI32ArrayAttr(edges),
        builder.getDenseI32ArrayAttr(conditionIndices), DenseI32ArrayAttr{},
        builder.getI64IntegerAttr(occurrenceSite), UnitAttr{},
        schedule::ContinuationSiteAttr{},
        sim::EventRegionAttr::get(function.getContext(),
                                  sim::EventRegion::Observed),
        drain);

    unit.setCurrent(drain);
    Value context = function.getBody().front().getArgument(0);
    Value cohort = sim::SimClockOccurrenceConsumeOp::create(
        builder, location, builder.getI64Type(), context,
        builder.getI64IntegerAttr(occurrenceSite));
    Value hasCohort = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::ne, cohort, zero);
    cf::CondBranchOp::create(builder, location, hasCohort, process,
                             ValueRange{}, wait, ValueRange{});

    unit.setCurrent(process);
    // IEEE 1800-2023 20.11 (LRM 42096–42104) kills all live attempts.
    // Clear every clock destination's pending tokens before this cohort
    // consumes them, even if $asserton ran after the kill.
    SmallVector<Value> liveStorages(tokenStorages.begin(), tokenStorages.end());
    llvm::append_range(liveStorages, conjunctionCounts);
    if (failed(cancelKilledSample(liveStorages, allQueues)))
      return failure();
    if (localMonitor) {
      sim::SimRefStoreOp::create(builder, location, zero, localSuccess);
      sim::SimRefStoreOp::create(builder, location, zero, localFailure);
    }
    // Direct iff handles stay on the scheduler hot path. Arbitrary explicit
    // and declared clocking-block iff expressions are sampled once for the
    // finalized occurrence cohort and mask only their corresponding clock.
    // This keeps compiler work O(clocks) and avoids a runtime expression
    // interpreter or per-stage observers.
    Value cohortMask = arith::ConstantOp::create(builder, location, stateType,
                                                 builder.getI64IntegerAttr(-1));
    for (auto [index, condition] : llvm::enumerate(postConditions)) {
      if (!condition)
        continue;
      bool savedSampleAssertionValues = sampleAssertionValues;
      Operation *savedSampledClock = activeSampledClock;
      sampleAssertionValues = true;
      activeSampledClock = clocks[index];
      FailureOr<Value> value = unit.lowerExpression(condition);
      if (failed(value)) {
        sampleAssertionValues = savedSampleAssertionValues;
        activeSampledClock = savedSampledClock;
        return failure();
      }
      FailureOr<Value> truth =
          unit.truthValue(*value, getSemanticLocation(condition));
      sampleAssertionValues = savedSampleAssertionValues;
      activeSampledClock = savedSampledClock;
      if (failed(truth))
        return failure();
      Value bit = arith::ConstantOp::create(
          builder, location, stateType,
          builder.getI64IntegerAttr(uint64_t{1} << index));
      Value cleared = arith::XOrIOp::create(builder, location, bit, cohortMask);
      Value qualified = arith::SelectOp::create(builder, location, *truth,
                                                cohortMask, cleared);
      cohort = arith::AndIOp::create(builder, location, cohort, qualified);
    }
    auto bitPresent = [&](unsigned index) -> Value {
      Value bit = arith::ConstantOp::create(
          builder, location, stateType,
          builder.getI64IntegerAttr(uint64_t{1} << index));
      Value selected = arith::AndIOp::create(builder, location, cohort, bit);
      return arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                   selected, zero);
    };
    SmallVector<Value, 8> present;
    for (unsigned index : stageClockIndices)
      present.push_back(bitPresent(index));

    if (localMonitor) {
      // IEEE 1800-2023 16.13.7 (LRM 30969–30982) initializes locals
      // at the leading clock. Keep each attempt's values through its handoff.
      // Process old destination queues in reverse route order, so payloads
      // added by this cohort cannot consume its strictly-later clock.
      Value one = arith::ConstantIntOp::create(builder, location, 1, 64);
      auto increment = [&](Value &count, Value amount) {
        count = arith::AddIOp::create(builder, location, count, amount);
      };
      auto queuePayload = [&](size_t index, ArrayRef<Value> payload) {
        for (auto [queue, value] :
             llvm::zip_equal(payloadQueues[index], payload))
          sim::SimQueuePushBackOp::create(builder, location, queue, value);
        Value storage = tokenStorages[index];
        Value count =
            sim::SimRefLoadOp::create(builder, location, stateType, storage);
        increment(count, one);
        sim::SimRefStoreOp::create(builder, location, count, storage);
      };
      auto runFrom = [&](size_t first,
                         SmallVector<Value> payload) -> LogicalResult {
        Block *end = unit.addBlock();
        for (size_t index = first; index != multiClockSequence.stages.size();
             ++index) {
          const MultiClockSequenceStage &stage =
              multiClockSequence.stages[index];
          if (index != first && stage.delay != 0) {
            if (stage.delay == MultiClockSequenceStage::kAtOrAfterTick) {
              Block *defer = unit.addBlock();
              Block *current = unit.addBlock();
              cf::CondBranchOp::create(builder, location, present[index],
                                       current, ValueRange{}, defer,
                                       ValueRange{});
              unit.setCurrent(defer);
              queuePayload(index, payload);
              unit.emitBranch(end);
              unit.setCurrent(current);
            } else {
              queuePayload(index, payload);
              unit.emitBranch(end);
              unit.setCurrent(end);
              return success();
            }
          }
          llvm::SaveAndRestore<bool> sampled(sampleAssertionValues, true);
          llvm::SaveAndRestore<Operation *> sampledClock(activeSampledClock,
                                                         stage.clock);
          bindLocals(payload);
          Value matches = present[index];
          for (Operation *predicate : stage.predicates) {
            FailureOr<Value> value = unit.lowerExpression(predicate);
            if (failed(value))
              return failure();
            FailureOr<Value> truth =
                unit.truthValue(*value, getSemanticLocation(predicate));
            if (failed(truth))
              return failure();
            matches = arith::AndIOp::create(builder, location, matches, *truth);
          }
          Block *matched = unit.addBlock();
          Block *missed = unit.addBlock();
          cf::CondBranchOp::create(builder, location, matches, matched,
                                   ValueRange{}, missed, ValueRange{});
          unit.setCurrent(missed);
          Value result = stage.antecedent ? localSuccess : localFailure;
          Value count =
              sim::SimRefLoadOp::create(builder, location, stateType, result);
          increment(count, one);
          sim::SimRefStoreOp::create(builder, location, count, result);
          unit.emitBranch(end);
          unit.setCurrent(matched);
          FailureOr<SmallVector<Value>> updated =
              applyMatchItems(stage.matchItems, std::move(payload));
          if (failed(updated))
            return failure();
          payload = std::move(*updated);
        }
        Value count = sim::SimRefLoadOp::create(builder, location, stateType,
                                                localSuccess);
        sim::SimRefStoreOp::create(
            builder, location,
            arith::AddIOp::create(builder, location, count, one), localSuccess);
        unit.emitBranch(end);
        unit.setCurrent(end);
        return success();
      };
      for (size_t index = multiClockSequence.stages.size(); index-- > 0;) {
        if (!tokenStorages[index])
          continue;
        Block *drainPayloads = unit.addBlock();
        Block *evaluate = unit.addBlock();
        Block *after = unit.addBlock();
        drainPayloads->addArgument(stateType, location);
        Value count = sim::SimRefLoadOp::create(builder, location, stateType,
                                                tokenStorages[index]);
        Value amount = arith::SelectOp::create(builder, location,
                                               present[index], count, zero);
        cf::BranchOp::create(builder, location, drainPayloads,
                             ValueRange{amount});
        unit.setCurrent(drainPayloads);
        Value left = drainPayloads->getArgument(0);
        Value pending = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::ne, left, zero);
        cf::CondBranchOp::create(builder, location, pending, evaluate,
                                 ValueRange{}, after, ValueRange{});
        unit.setCurrent(evaluate);
        Value next = arith::SubIOp::create(builder, location, left, one);
        sim::SimRefStoreOp::create(builder, location, next,
                                   tokenStorages[index]);
        SmallVector<Value> payload;
        for (auto [queue, local] :
             llvm::zip_equal(payloadQueues[index], locals))
          payload.push_back(sim::SimQueuePopOp::create(
              builder, location, local.type, queue, next));
        if (failed(runFrom(index, std::move(payload))))
          return failure();
        cf::BranchOp::create(builder, location, drainPayloads,
                             ValueRange{next});
        unit.setCurrent(after);
      }
      Value enabled = bitPresent(sourceClockIndex);
      if (Value control = queryAttemptEnabled())
        enabled = arith::AndIOp::create(builder, location, enabled, control);
      Block *launch = unit.addBlock();
      Block *report = unit.addBlock();
      cf::CondBranchOp::create(builder, location, enabled, launch, ValueRange{},
                               report, ValueRange{});
      unit.setCurrent(launch);
      FailureOr<SmallVector<Value>> payload = initializeLocals();
      if (failed(payload))
        return failure();
      if (multiClockSequence.stages.front().delay == 1)
        queuePayload(0, *payload);
      else if (failed(runFrom(0, std::move(*payload))))
        return failure();
      unit.emitBranch(report);

      unit.setCurrent(report);
      scheduleCount(
          sim::SimRefLoadOp::create(builder, location, stateType, localSuccess),
          true);
      scheduleCount(
          sim::SimRefLoadOp::create(builder, location, stateType, localFailure),
          false);
      cf::BranchOp::create(builder, location, drain);
      return success();
    }

    SmallVector<Value, 8> stageMatches;
    for (const MultiClockSequenceStage &stage : multiClockSequence.stages) {
      bool savedSampleAssertionValues = sampleAssertionValues;
      Operation *savedSampledClock = activeSampledClock;
      sampleAssertionValues = true;
      activeSampledClock = stage.clock;
      Value matches = arith::ConstantOp::create(
          builder, location, builder.getI1Type(), builder.getBoolAttr(true));
      for (Operation *predicate : stage.predicates) {
        FailureOr<Value> value = unit.lowerExpression(predicate);
        if (failed(value)) {
          sampleAssertionValues = savedSampleAssertionValues;
          activeSampledClock = savedSampledClock;
          return failure();
        }
        FailureOr<Value> truth =
            unit.truthValue(*value, getSemanticLocation(predicate));
        if (failed(truth)) {
          sampleAssertionValues = savedSampleAssertionValues;
          activeSampledClock = savedSampledClock;
          return failure();
        }
        matches = arith::AndIOp::create(builder, location, matches, *truth);
      }
      sampleAssertionValues = savedSampleAssertionValues;
      activeSampledClock = savedSampledClock;
      stageMatches.push_back(matches);
    }

    Value successCount = zero;
    Value failureCount = zero;
    SmallVector<Value, 8> nextAmounts(multiClockSequence.stages.size(), zero);
    auto add = [&](Value &destination, Value amount) {
      destination =
          arith::AddIOp::create(builder, location, destination, amount);
    };
    auto selectAmount = [&](Value condition, Value amount) -> Value {
      return arith::SelectOp::create(builder, location, condition, amount,
                                     zero);
    };
    // Attempts that fail at `stage`; an antecedent mismatch is vacuous.
    auto addMismatch = [&](size_t stage, Value amount) {
      add(multiClockSequence.stages[stage].antecedent ? successCount
                                                      : failureCount,
          amount);
    };
    // IEEE 1800-2023 16.13.2 (LRM 30441–30469) starts both
    // conjuncts at the first later tick of their respective clocks. An
    // attempt retains only those branches that have yet to see their tick.
    SmallVector<Value, bothConjuncts> nextConjunctionCounts(
        conjunctionCounts.size(), zero);
    if (!conjunctionCounts.empty()) {
      Value trueValue = arith::ConstantIntOp::create(builder, location, 1, 1);
      for (unsigned waiting = 1; waiting <= bothConjuncts; ++waiting) {
        Value count = sim::SimRefLoadOp::create(builder, location, stateType,
                                                conjunctionCounts[waiting - 1]);
        Value valid = trueValue;
        SmallVector<Value, conjunctionOperands> remains;
        for (unsigned branch = 0; branch < conjunctionOperands; ++branch) {
          unsigned bit = 1u << branch;
          if (!(waiting & bit)) {
            remains.push_back(
                arith::ConstantIntOp::create(builder, location, 0, 1));
            continue;
          }
          size_t index = linearStageCount + branch;
          Value waitingForClock = arith::XOrIOp::create(
              builder, location, present[index], trueValue);
          remains.push_back(waitingForClock);
          Value branchValid = arith::OrIOp::create(
              builder, location, waitingForClock, stageMatches[index]);
          valid = arith::AndIOp::create(builder, location, valid, branchValid);
        }
        Value live = selectAmount(valid, count);
        add(failureCount,
            arith::SubIOp::create(builder, location, count, live));
        for (unsigned destination = 0; destination <= bothConjuncts;
             ++destination) {
          if ((destination & waiting) != destination)
            continue;
          Value moved = trueValue;
          for (unsigned branch = 0; branch < conjunctionOperands; ++branch) {
            Value selected = remains[branch];
            if (!(destination & (1u << branch)))
              selected =
                  arith::XOrIOp::create(builder, location, selected, trueValue);
            moved = arith::AndIOp::create(builder, location, moved, selected);
          }
          Value &total = destination ? nextConjunctionCounts[destination - 1]
                                     : successCount;
          add(total, selectAmount(moved, live));
        }
      }
    }
    auto routeAfter = [&](size_t completed, Value amount) {
      for (size_t index = completed + 1; index < linearStageCount; ++index) {
        uint8_t delay = multiClockSequence.stages[index].delay;
        if (delay == 1) {
          add(nextAmounts[index], amount);
          return;
        }
        // At or after: wait for the clock unless it ticks in this cohort.
        if (delay == MultiClockSequenceStage::kAtOrAfterTick) {
          Value now = selectAmount(present[index], amount);
          add(nextAmounts[index],
              arith::SubIOp::create(builder, location, amount, now));
          amount = now;
        }
        Value eligible = arith::AndIOp::create(
            builder, location, present[index], stageMatches[index]);
        Value matched = selectAmount(eligible, amount);
        addMismatch(index,
                    arith::SubIOp::create(builder, location, amount, matched));
        amount = matched;
      }
      if (nextConjunctionCounts.empty())
        add(successCount, amount);
      else
        add(nextConjunctionCounts.back(), amount);
    };

    // Existing ##1 tokens see this cohort first. A token created by the source
    // occurrence below cannot consume the same cohort, which is the exact
    // nearest-strictly-later rule rather than an artifact of publication order.
    for (size_t index = 0; index < linearStageCount; ++index) {
      if (!tokenStorages[index])
        continue;
      Value amount = sim::SimRefLoadOp::create(builder, location, stateType,
                                               tokenStorages[index]);
      Value consumed = selectAmount(present[index], amount);
      Value retained =
          arith::SubIOp::create(builder, location, amount, consumed);
      add(nextAmounts[index], retained);
      Value matched = selectAmount(stageMatches[index], consumed);
      addMismatch(index,
                  arith::SubIOp::create(builder, location, consumed, matched));
      routeAfter(index, matched);
    }

    Value oneAmount = arith::ConstantOp::create(builder, location, stateType,
                                                builder.getI64IntegerAttr(1));
    Value sourceAmount = selectAmount(bitPresent(sourceClockIndex), oneAmount);
    if (Value enabled = queryAttemptEnabled())
      sourceAmount = selectAmount(enabled, sourceAmount);
    if (multiClockSequence.stages.front().delay == 1) {
      add(nextAmounts.front(), sourceAmount);
    } else {
      Value eligible = arith::AndIOp::create(builder, location, present.front(),
                                             stageMatches.front());
      Value matched = selectAmount(eligible, sourceAmount);
      addMismatch(
          0, arith::SubIOp::create(builder, location, sourceAmount, matched));
      routeAfter(0, matched);
    }

    for (auto [index, storage] : llvm::enumerate(tokenStorages))
      if (storage)
        sim::SimRefStoreOp::create(builder, location, nextAmounts[index],
                                   storage);
    for (auto [storage, count] :
         llvm::zip_equal(conjunctionCounts, nextConjunctionCounts))
      sim::SimRefStoreOp::create(builder, location, count, storage);
    scheduleCount(successCount, true);
    scheduleCount(failureCount, false);
    cf::BranchOp::create(builder, location, drain);
    return success();
  }

  if (branchingAntecedent) {
    sim::mark<sim::metadata::BranchingAntecedentMonitor>(function);
    sim::mark<sim::metadata::BranchingAntecedentResultCoalescer>(function);
    sim::set<sim::metadata::BranchingAntecedentAlternatives>(
        function, builder.getI64IntegerAttr(antecedentAlternatives.size()));
    sim::set<sim::metadata::BranchingAntecedentMatchChannels>(
        function, builder.getI64IntegerAttr(antecedentAlternatives.size()));
    size_t currentTickChannels = llvm::count_if(
        antecedentAlternatives, [](const FixedSequence &alternative) {
          return alternative.currentTickConsequentStart;
        });
    if (currentTickChannels != 0) {
      sim::set<sim::metadata::MixedEmptyAntecedentCurrentTickChannels>(
          function, builder.getI64IntegerAttr(currentTickChannels));
      sim::set<sim::metadata::MixedEmptyAntecedentHandoffChannels>(
          function, builder.getI64IntegerAttr(antecedentAlternatives.size() -
                                              currentTickChannels));
    }
    if (combinedBoundedBranching) {
      sim::set<sim::metadata::BranchingConsequentAlternatives>(
          function, builder.getI64IntegerAttr(consequentAlternatives.size()));
      sim::set<sim::metadata::CombinedBoundedBranchingPairs>(
          function, builder.getI64IntegerAttr(antecedentAlternatives.size() *
                                              consequentAlternatives.size()));
      sim::set<sim::metadata::CombinedBoundedBranchingPairsBeforeMinimization>(
          function,
          builder.getI64IntegerAttr(antecedentAlternativeAdmissionCount *
                                    consequentAlternativeAdmissionCount));
      sim::mark<sim::metadata::CombinedBoundedBranchingMonitor>(function);
      if (combinedBooleanBranching) {
        sim::mark<sim::metadata::CombinedBooleanBranchingMonitor>(function);
        sim::set<sim::metadata::CombinedBooleanBranchingPairs>(
            function, builder.getI64IntegerAttr(antecedentAlternatives.size() *
                                                consequentAlternatives.size()));
        sim::set<
            sim::metadata::CombinedBooleanBranchingPairsBeforeMinimization>(
            function,
            builder.getI64IntegerAttr(antecedentAlternativeAdmissionCount *
                                      consequentAlternativeAdmissionCount));
      }
    }

    if (localMonitor && failed(prepareAssertionLocals()))
      return failure();
    llvm::SaveAndRestore<bool> conditional(conditionalAssertionEvaluation,
                                           conditionalAssertionEvaluation ||
                                               localMonitor);

    size_t consequentAlternativeCount =
        combinedBoundedBranching && !combinedBooleanBranching
            ? consequentAlternatives.size()
            : 1;
    auto getConsequentAlternative = [&](size_t index) -> const FixedSequence & {
      return combinedBoundedBranching && !combinedBooleanBranching
                 ? consequentAlternatives[index]
                 : sequence;
    };

    SmallVector<Value> alternativeStates;
    alternativeStates.reserve(antecedentAlternatives.size());
    for (const FixedSequence &alternative : antecedentAlternatives) {
      if (alternative.ages.size() == 1) {
        alternativeStates.push_back(Value{});
        continue;
      }
      alternativeStates.push_back(sim::SimRefAllocOp::create(
          builder, location,
          sim::RefType::get(function.getContext(), stateType), zero));
    }
    auto channelIsNonoverlapped = [&](size_t channel) {
      return nonoverlapped &&
             !antecedentAlternatives[channel].currentTickConsequentStart;
    };
    // One source property attempt may produce several antecedent matches.
    // Their consequent evaluations are obligations of that one attempt, not
    // independent property results.  Retain a saw-match bit by original
    // source age until all antecedent paths and consequent obligations for the
    // attempt have resolved.  The last possible result age is the last
    // antecedent end point followed by the consequent horizon (plus the
    // nonoverlap handoff).
    size_t sourceAttemptHorizon = 1;
    for (auto [channel, alternative] : llvm::enumerate(antecedentAlternatives))
      for (size_t consequentIndex = 0;
           consequentIndex < consequentAlternativeCount; ++consequentIndex)
        sourceAttemptHorizon =
            std::max(sourceAttemptHorizon,
                     alternative.ages.size() - 1 +
                         (channelIsNonoverlapped(channel) ? 1 : 0) +
                         getConsequentAlternative(consequentIndex).ages.size());
    sim::set<sim::metadata::BranchingAntecedentResultHorizon>(
        function, builder.getI64IntegerAttr(sourceAttemptHorizon));
    Value matchedState;
    if (sourceAttemptHorizon > 1)
      matchedState = sim::SimRefAllocOp::create(
          builder, location,
          sim::RefType::get(function.getContext(), stateType), zero);

    auto consequentStateIndex = [&](size_t channel, size_t consequentIndex) {
      return channel * consequentAlternativeCount + consequentIndex;
    };
    bool consequentNeedsState = false;
    SmallVector<Value> consequentStates(antecedentAlternatives.size() *
                                        consequentAlternativeCount);
    for (size_t channel = 0; channel < antecedentAlternatives.size(); ++channel)
      for (size_t consequentIndex = 0;
           consequentIndex < consequentAlternativeCount; ++consequentIndex) {
        const FixedSequence &consequent =
            getConsequentAlternative(consequentIndex);
        if (consequent.ages.size() == 1 && !channelIsNonoverlapped(channel))
          continue;
        consequentNeedsState = true;
        consequentStates[consequentStateIndex(channel, consequentIndex)] =
            sim::SimRefAllocOp::create(
                builder, location,
                sim::RefType::get(function.getContext(), stateType), zero);
      }

    // IEEE 1800-2023 16.10 (LRM 28466–28472) lets the matched branch's
    // local values flow out of an or. Keep one payload per branch and age
    // so simultaneous antecedent matches test independent consequents.
    using BranchLocalCells = SmallVector<SmallVector<Value>>;
    auto allocateLocalCells = [&](size_t ageCount) {
      BranchLocalCells cells(ageCount);
      for (const LocalState &local : locals) {
        Value initial = createDefaultValue(builder, location, local.type);
        assert(initial && "checked packed assertion-local type");
        for (SmallVector<Value> &age : cells)
          age.push_back(sim::SimRefAllocOp::create(
              builder, location,
              sim::RefType::get(function.getContext(), local.type), initial));
      }
      return cells;
    };
    SmallVector<BranchLocalCells> antecedentLocals, consequentLocals;
    if (localMonitor) {
      for (const FixedSequence &alternative : antecedentAlternatives)
        antecedentLocals.push_back(allocateLocalCells(alternative.ages.size()));
      for (size_t channel = 0; channel != antecedentAlternatives.size();
           ++channel)
        for (size_t consequent = 0; consequent != consequentAlternativeCount;
             ++consequent)
          consequentLocals.push_back(allocateLocalCells(
              getConsequentAlternative(consequent).ages.size()));
    }
    auto loadLocalCells = [&](ArrayRef<Value> cells) {
      SmallVector<Value> payload;
      for (auto [cell, local] : llvm::zip_equal(cells, locals))
        payload.push_back(
            sim::SimRefLoadOp::create(builder, location, local.type, cell));
      return payload;
    };
    auto storeLocalCells = [&](ArrayRef<Value> cells, ArrayRef<Value> payload) {
      for (auto [cell, value] : llvm::zip_equal(cells, payload))
        sim::SimRefStoreOp::create(builder, location, value, cell);
    };

    SmallVector<Value> branchingStateStorages;
    for (Value storage : alternativeStates)
      if (storage)
        branchingStateStorages.push_back(storage);
    if (matchedState)
      branchingStateStorages.push_back(matchedState);
    if (consequentNeedsState)
      for (Value storage : consequentStates)
        if (storage)
          branchingStateStorages.push_back(storage);
    if (failed(outlineDisableObserver(branchingStateStorages)))
      return failure();

    // At end of simulation, no pending antecedent path can produce another
    // match. A pending consequent completes according to intrinsic temporal
    // unary strength when present, otherwise the directive's default sequence
    // strength (weak for assert/assume, strong for cover/restrict).
    // Finalize those states by original source-attempt age, rather than by
    // antecedent alternative or consequent channel, so an evaluation still
    // produces at most one action callback.
    auto outlineBranchingAntecedentEndOfSimulation = [&]() -> LogicalResult {
      if (sourceAttemptHorizon <= 1 || branchingStateStorages.empty())
        return success();

      bool operandStrong = sequence.intrinsicEndStrong.value_or(!assertion);
      bool antecedentCanRemainPending = llvm::any_of(
          alternativeStates, [](Value storage) { return bool(storage); });
      bool operandPassPossible =
          followedBy ? !operandStrong
                     : !operandStrong || antecedentCanRemainPending;
      bool operandFailPossible =
          followedBy ? operandStrong || antecedentCanRemainPending
                     : operandStrong;
      bool passPossible =
          temporalNegation ? operandFailPossible : operandPassPossible;
      bool failPossible =
          temporalNegation ? operandPassPossible : operandFailPossible;
      bool emitPass = passPossible && passReport.has_value();
      bool emitFail = failPossible && failReport.has_value();
      if (!emitPass && !emitFail)
        return success();

      auto design = function->getParentOfType<sim::SimDesignOp>();
      if (!design)
        return function.emitError(
                   "branching antecedent finalization requires a simulation "
                   "design"),
               failure();

      Location finalLocation = getSemanticLocation(implication);
      StringRef strengthSpelling = operandStrong ? "strong" : "weak";
      sim::mark<sim::metadata::BranchingAntecedentEosCoalescer>(function);
      sim::set<sim::metadata::BranchingAntecedentConsequentEosStrength>(
          function, builder.getStringAttr(strengthSpelling));

      uint64_t scopeID = 0;
      std::string parentHierarchy = function.getSymName().str();
      uint64_t parentID = function.getCodeUnitId().value_or(0);
      for (sim::SimCodeUnitDeclOp declaration :
           design.getBody().front().getOps<sim::SimCodeUnitDeclOp>()) {
        if (declaration.getId() != parentID)
          continue;
        scopeID = declaration.getScopeId();
        parentHierarchy = declaration.getHierarchicalName().str();
        break;
      }

      Value context = function.getBody().front().getArgument(0);
      SmallVector<Value> captures{context};
      DenseMap<Value, unsigned> captureIndices;
      captureIndices.try_emplace(context, 0);
      auto captureValue = [&](Value value) {
        auto [entry, inserted] =
            captureIndices.try_emplace(value, captures.size());
        if (inserted)
          captures.push_back(value);
        return entry->second;
      };

      SmallVector<std::optional<unsigned>> alternativeCaptureIndices;
      alternativeCaptureIndices.reserve(alternativeStates.size());
      for (Value storage : alternativeStates)
        alternativeCaptureIndices.push_back(
            storage ? std::optional<unsigned>(captureValue(storage))
                    : std::nullopt);
      std::optional<unsigned> matchedCaptureIndex;
      if (matchedState)
        matchedCaptureIndex = captureValue(matchedState);
      SmallVector<std::optional<unsigned>> consequentCaptureIndices;
      consequentCaptureIndices.reserve(consequentStates.size());
      for (Value storage : consequentStates)
        consequentCaptureIndices.push_back(
            storage ? std::optional<unsigned>(captureValue(storage))
                    : std::nullopt);

      struct FinalReportInfo {
        ReportCallback *report = nullptr;
        sim::SimFuncOp function;
        SmallVector<unsigned> captureIndices;
      };
      std::optional<FinalReportInfo> finalPass;
      std::optional<FinalReportInfo> finalFail;
      auto prepareReportCaptures = [&](ReportCallback &report) {
        FinalReportInfo info;
        info.report = &report;
        for (Value capture : report.captures)
          info.captureIndices.push_back(captureValue(capture));
        return info;
      };
      if (emitPass)
        finalPass = prepareReportCaptures(*passReport);
      if (emitFail)
        finalFail = prepareReportCaptures(*failReport);

      SmallVector<Type> inputs;
      SmallVector<DictionaryAttr> argumentAttrs;
      for (auto [index, capture] : llvm::enumerate(captures)) {
        inputs.push_back(capture.getType());
        SmallVector<NamedAttribute> metadata;
        if (auto argument = dyn_cast<BlockArgument>(capture);
            argument && argument.getOwner() == &function.getBody().front()) {
          if (DictionaryAttr source =
                  function.getArgAttrDict(argument.getArgNumber()))
            llvm::append_range(metadata, source);
        }
        if (metadata.empty())
          metadata.push_back(
              sim::named<sim::metadata::CaptureKind>(sim::CaptureKindAttr::get(
                  function.getContext(), index == 0
                                             ? sim::CaptureKind::Context
                                             : sim::CaptureKind::Formal)));
        if (isa<sim::RefType>(capture.getType()) &&
            !isStaticallyAllocatedOverrideTarget(capture))
          metadata.push_back(
              sim::named<sim::metadata::AutomaticReferenceCapture>(
                  builder.getUnitAttr()));
        argumentAttrs.push_back(builder.getDictionaryAttr(metadata));
      }

      OpBuilder outlineBuilder(function);
      outlineBuilder.setInsertionPoint(function);
      auto outlineFinalReport = [&](FinalReportInfo &info,
                                    StringRef resultSpelling) {
        std::string symbol =
            (function.getSymName() + ".$concurrent_eos_branch_report." +
             Twine(node) + "." + resultSpelling)
                .str();
        std::string identity = (function.getSymName() +
                                ".$concurrent_eos_branch_report_identity." +
                                Twine(node) + "." + resultSpelling)
                                   .str();
        uint64_t codeUnitID = stableCodeUnitID(identity);
        std::string hierarchy =
            (Twine(parentHierarchy) + ".$concurrent_eos_branch_report." +
             Twine(node) + "." + resultSpelling)
                .str();
        sim::SimCodeUnitDeclOp::create(
            outlineBuilder, finalLocation, codeUnitID, scopeID,
            sim::EntryKind::Fork, outlineBuilder.getStringAttr(hierarchy),
            outlineBuilder.getStringAttr(
                "branching antecedent end-of-simulation report"),
            outlineBuilder.getUnitAttr());
        Operation *clonedReport = info.report->function->clone();
        info.function = cast<sim::SimFuncOp>(clonedReport);
        info.function.setSymName(symbol);
        info.function->setAttr("entry_kind",
                               sim::EntryKindAttr::get(function.getContext(),
                                                       sim::EntryKind::Fork));
        info.function->setAttr("home_region", sim::EventRegionAttr::get(
                                                  function.getContext(),
                                                  sim::EventRegion::Reactive));
        info.function->setAttr(
            "domain", sim::ExecutionDomainAttr::get(
                          function.getContext(), sim::ExecutionDomain::Design));
        info.function->setAttr("code_unit_id",
                               outlineBuilder.getI64IntegerAttr(codeUnitID));
        sim::set<sim::metadata::HierarchicalName>(
            info.function, outlineBuilder.getStringAttr(hierarchy));
        sim::mark<sim::metadata::ConcurrentEosReport>(info.function);
        sim::mark<sim::metadata::BranchingAntecedentEosReport>(info.function);
        outlineBuilder.insert(clonedReport);
      };
      if (finalPass)
        outlineFinalReport(*finalPass, "pass");
      if (finalFail)
        outlineFinalReport(*finalFail, "fail");

      std::string coordinatorSymbol =
          (function.getSymName() + ".$concurrent_eos_branch." + Twine(node))
              .str();
      std::string coordinatorIdentity =
          (function.getSymName() + ".$concurrent_eos_branch_identity." +
           Twine(node))
              .str();
      uint64_t coordinatorCodeUnitID = stableCodeUnitID(coordinatorIdentity);
      std::string coordinatorHierarchy =
          (Twine(parentHierarchy) + ".$concurrent_eos_branch." + Twine(node))
              .str();
      sim::SimCodeUnitDeclOp::create(
          outlineBuilder, finalLocation, coordinatorCodeUnitID, scopeID,
          sim::EntryKind::Final,
          outlineBuilder.getStringAttr(coordinatorHierarchy),
          outlineBuilder.getStringAttr(
              "branching antecedent end-of-simulation coordinator"),
          outlineBuilder.getUnitAttr());
      SmallVector<NamedAttribute> attributes{
          sim::named<sim::metadata::Bindings>(outlineBuilder.getArrayAttr({})),
          outlineBuilder.getNamedAttr(
              "code_unit_id",
              outlineBuilder.getI64IntegerAttr(coordinatorCodeUnitID)),
          outlineBuilder.getNamedAttr("internal", outlineBuilder.getUnitAttr()),
          outlineBuilder.getNamedAttr(
              "home_region",
              sim::EventRegionAttr::get(function.getContext(),
                                        sim::EventRegion::Active)),
          outlineBuilder.getNamedAttr(
              "domain",
              sim::ExecutionDomainAttr::get(function.getContext(),
                                            sim::ExecutionDomain::Design)),
          sim::named<sim::metadata::HierarchicalName>(
              outlineBuilder.getStringAttr(coordinatorHierarchy)),
      };
      sim::SimFuncOp coordinator = sim::SimFuncOp::create(
          outlineBuilder, finalLocation, coordinatorSymbol,
          FunctionType::get(function.getContext(), inputs, TypeRange{}),
          sim::EntryKind::Final, attributes, argumentAttrs);
      SymbolTable::setSymbolVisibility(coordinator,
                                       SymbolTable::Visibility::Private);
      ::talos::schedule::set<
          ::talos::schedule::Field::ConcurrentEosCoordinator>(
          coordinator, builder.getUnitAttr());
      sim::mark<sim::metadata::BranchingAntecedentEosCoalescer>(coordinator);
      ::talos::schedule::set<::talos::schedule::Field::DetachedControls>(
          coordinator, builder.getUnitAttr());

      Block *current = &coordinator.getBody().front();
      OpBuilder finalBuilder = OpBuilder::atBlockEnd(current);
      Value finalZero =
          arith::ConstantOp::create(finalBuilder, finalLocation, stateType,
                                    finalBuilder.getI64IntegerAttr(0));
      Value finalFalse = arith::ConstantOp::create(
          finalBuilder, finalLocation, finalBuilder.getI1Type(),
          finalBuilder.getBoolAttr(false));
      Value finalTrue = arith::ConstantOp::create(
          finalBuilder, finalLocation, finalBuilder.getI1Type(),
          finalBuilder.getBoolAttr(true));
      auto loadCapturedState = [&](std::optional<unsigned> index) -> Value {
        if (!index)
          return {};
        return sim::SimRefLoadOp::create(
            finalBuilder, finalLocation, stateType,
            coordinator.getBody().front().getArgument(*index));
      };
      SmallVector<Value> finalAlternativeStates;
      for (std::optional<unsigned> index : alternativeCaptureIndices)
        finalAlternativeStates.push_back(loadCapturedState(index));
      Value finalMatchedState = loadCapturedState(matchedCaptureIndex);
      SmallVector<Value> finalConsequentStates;
      for (std::optional<unsigned> index : consequentCaptureIndices)
        finalConsequentStates.push_back(loadCapturedState(index));

      auto bitIsSet = [&](Value state, uint64_t bit) -> Value {
        Value mask = arith::ConstantOp::create(
            finalBuilder, finalLocation, stateType,
            finalBuilder.getI64IntegerAttr(uint64_t{1} << bit));
        Value present =
            arith::AndIOp::create(finalBuilder, finalLocation, state, mask);
        return arith::CmpIOp::create(finalBuilder, finalLocation,
                                     arith::CmpIPredicate::ne, present,
                                     finalZero);
      };
      auto emitFinalReportWhen = [&](Value condition, FinalReportInfo &info,
                                     StringRef resultSpelling,
                                     uint64_t sourceAge) {
        Block *reportBlock = new Block;
        Block *continuation = new Block;
        coordinator.getBody().push_back(reportBlock);
        coordinator.getBody().push_back(continuation);
        finalBuilder.setInsertionPointToEnd(current);
        auto dispatch = cf::CondBranchOp::create(
            finalBuilder, finalLocation, condition, reportBlock, ValueRange{},
            continuation, ValueRange{});
        sim::set<sim::metadata::BranchingAntecedentEosResult>(
            dispatch, builder.getStringAttr(resultSpelling));
        sim::set<sim::metadata::BranchingAntecedentEosSourceAge>(
            dispatch, builder.getI64IntegerAttr(sourceAge));

        OpBuilder reportBuilder = OpBuilder::atBlockEnd(reportBlock);
        SmallVector<Value> operands;
        for (auto [capture, index] :
             llvm::zip_equal(info.report->captures, info.captureIndices)) {
          Value argument = coordinator.getBody().front().getArgument(index);
          operands.push_back(argument);
          if (capture == disableEpoch || capture == killEpochStorage)
            operands.push_back(sim::SimRefLoadOp::create(
                reportBuilder, info.report->location, stateType, argument));
        }
        auto spawn = sim::SimSpawnOp::create(
            reportBuilder, info.report->location,
            info.function.getSymNameAttr(), operands, ArrayAttr{}, ArrayAttr{});
        sim::set<sim::metadata::BranchingAntecedentEosResult>(
            spawn, builder.getStringAttr(resultSpelling));
        sim::set<sim::metadata::BranchingAntecedentEosSourceAge>(
            spawn, builder.getI64IntegerAttr(sourceAge));
        cf::BranchOp::create(reportBuilder, finalLocation, continuation);
        current = continuation;
      };

      // Stored state is already shifted for the next clock. Therefore a bit's
      // index is the source-attempt age seen by this phase-final process.
      for (uint64_t sourceAge = sourceAttemptHorizon; sourceAge-- > 1;) {
        finalBuilder.setInsertionPointToEnd(current);
        Value antecedentPending = finalFalse;
        for (auto [index, alternative] :
             llvm::enumerate(antecedentAlternatives)) {
          if (!finalAlternativeStates[index] ||
              sourceAge >= alternative.ages.size())
            continue;
          antecedentPending = arith::OrIOp::create(
              finalBuilder, finalLocation, antecedentPending,
              bitIsSet(finalAlternativeStates[index], sourceAge));
        }

        Value consequentPending = finalFalse;
        for (size_t channel = 0; channel < antecedentAlternatives.size();
             ++channel)
          for (size_t consequentIndex = 0;
               consequentIndex < consequentAlternativeCount;
               ++consequentIndex) {
            Value state = finalConsequentStates[consequentStateIndex(
                channel, consequentIndex)];
            if (!state)
              continue;
            uint64_t antecedentEndAge =
                antecedentAlternatives[channel].ages.size() - 1;
            bool channelNonoverlapped = channelIsNonoverlapped(channel);
            uint64_t sourceOffset =
                antecedentEndAge + (channelNonoverlapped ? 1 : 0);
            if (sourceAge < sourceOffset)
              continue;
            uint64_t bit = sourceAge - sourceOffset;
            uint64_t firstBit = channelNonoverlapped ? 0 : 1;
            if (bit < firstBit ||
                bit >= getConsequentAlternative(consequentIndex).ages.size())
              continue;
            consequentPending =
                arith::OrIOp::create(finalBuilder, finalLocation,
                                     consequentPending, bitIsSet(state, bit));
          }

        Value matched = finalMatchedState
                            ? bitIsSet(finalMatchedState, sourceAge)
                            : finalFalse;
        Value active = arith::OrIOp::create(
            finalBuilder, finalLocation, antecedentPending,
            arith::OrIOp::create(finalBuilder, finalLocation, consequentPending,
                                 matched));
        Value operandPassed;
        if (followedBy)
          operandPassed = operandStrong ? finalFalse : consequentPending;
        else
          operandPassed =
              operandStrong
                  ? arith::XOrIOp::create(finalBuilder, finalLocation,
                                          consequentPending, finalTrue)
                        .getResult()
                  : finalTrue;
        Value operandFailed = arith::XOrIOp::create(finalBuilder, finalLocation,
                                                    operandPassed, finalTrue);
        Value resultPassed = temporalNegation ? operandFailed : operandPassed;
        Value resultFailed = temporalNegation ? operandPassed : operandFailed;
        Value passCondition = arith::AndIOp::create(finalBuilder, finalLocation,
                                                    active, resultPassed);
        Value failCondition = arith::AndIOp::create(finalBuilder, finalLocation,
                                                    active, resultFailed);
        if (finalPass)
          emitFinalReportWhen(passCondition, *finalPass, "pass", sourceAge);
        if (finalFail)
          emitFinalReportWhen(failCondition, *finalFail, "fail", sourceAge);
      }
      finalBuilder.setInsertionPointToEnd(current);
      sim::SimReturnOp::create(finalBuilder, finalLocation, ValueRange{});

      sim::SimSpawnOp::create(builder, finalLocation,
                              coordinator.getSymNameAttr(), captures,
                              ArrayAttr{}, ArrayAttr{});
      return success();
    };
    if (failed(outlineBranchingAntecedentEndOfSimulation()))
      return failure();

    Block *wait = unit.addBlock();
    Block *sample = unit.addBlock();
    unit.emitBranch(wait);
    unit.setCurrent(wait);
    if (failed(unit.emitEventSuspend(clock, sample)))
      return failure();
    wait->getTerminator()->setAttr(
        "resume_region",
        sim::EventRegionAttr::get(function.getContext(), monitorResumeRegion));
    unit.setCurrent(sample);
    Value attemptEnabled = queryAttemptEnabledForCoverage();
    emitEvaluationCoverageHit(attemptEnabled);

    if (failed(cancelDisabledSample(wait, branchingStateStorages)))
      return failure();
    if (failed(cancelKilledSample(branchingStateStorages)))
      return failure();

    bool savedSampleAssertionValues = sampleAssertionValues;
    sampleAssertionValues = true;
    Operation *savedSampledClock = activeSampledClock;
    activeSampledClock = clock;
    llvm::scope_exit restoreSampling([&] {
      sampleAssertionValues = savedSampleAssertionValues;
      activeSampledClock = savedSampledClock;
    });

    ensureAttemptEnabled(attemptEnabled);
    Value currentActionState = queryActionState();
    Value falseValue = arith::ConstantOp::create(
        builder, location, builder.getI1Type(), builder.getBoolAttr(false));
    Value trueValue = arith::ConstantOp::create(
        builder, location, builder.getI1Type(), builder.getBoolAttr(true));
    Value newAttemptActive = attemptEnabled ? attemptEnabled : trueValue;
    SmallVector<Value> antecedentPendingNext(sourceAttemptHorizon, falseValue);
    SmallVector<Value> consequentActive(sourceAttemptHorizon, falseValue);
    SmallVector<Value> consequentPendingNext(sourceAttemptHorizon, falseValue);
    SmallVector<Value> consequentSucceeded(sourceAttemptHorizon, falseValue);
    SmallVector<Value> consequentFailed(sourceAttemptHorizon, falseValue);
    SmallVector<SmallVector<Value>> consequentChannelSucceeded(
        antecedentAlternatives.size(),
        SmallVector<Value>(sourceAttemptHorizon, falseValue));
    SmallVector<Value> antecedentMatched(sourceAttemptHorizon, falseValue);
    llvm::DenseMap<Operation *, Value> predicateCache;
    llvm::DenseMap<std::pair<Operation *, Operation *>, Value> caseGuardCache;
    llvm::DenseMap<Operation *, Value> caseSelectorCache;
    auto evaluateAge = [&](const FixedSequenceAge &age,
                           ArrayRef<Value> payload = {}) -> FailureOr<Value> {
      bindLocals(payload);
      Value result = trueValue;
      auto evaluatePredicate = [&](Operation *predicate) -> FailureOr<Value> {
        if (auto found = predicateCache.find(predicate);
            !localMonitor && found != predicateCache.end())
          return found->second;
        FailureOr<Value> value = unit.lowerExpression(predicate);
        if (failed(value))
          return failure();
        FailureOr<Value> truth =
            unit.truthValue(*value, getSemanticLocation(predicate));
        if (failed(truth))
          return failure();
        if (!localMonitor)
          predicateCache[predicate] = *truth;
        return *truth;
      };
      for (Operation *predicate : age.predicates) {
        FailureOr<Value> truth = evaluatePredicate(predicate);
        if (failed(truth))
          return failure();
        result = arith::AndIOp::create(builder, location, result, *truth);
      }
      for (Operation *predicate : age.negatedPredicates) {
        FailureOr<Value> truth = evaluatePredicate(predicate);
        if (failed(truth))
          return failure();
        Value negated =
            arith::XOrIOp::create(builder, location, *truth, trueValue);
        result = arith::AndIOp::create(builder, location, result, negated);
      }
      for (const FixedSequenceAge::CaseGuard &guard : age.caseGuards) {
        std::pair<Operation *, Operation *> key{guard.selector, guard.label};
        Value matched;
        if (auto found = caseGuardCache.find(key);
            !localMonitor && found != caseGuardCache.end()) {
          matched = found->second;
        } else {
          Value selector;
          if (auto found = caseSelectorCache.find(guard.selector);
              !localMonitor && found != caseSelectorCache.end()) {
            selector = found->second;
          } else {
            FailureOr<Value> lowered = unit.lowerExpression(guard.selector);
            if (failed(lowered))
              return failure();
            selector = *lowered;
            if (!localMonitor)
              caseSelectorCache[guard.selector] = selector;
          }
          FailureOr<Value> comparison = unit.lowerCaseLabel(
              selector, selector.getType(), guard.selector, guard.label,
              semantic::SVCaseCondition::Normal);
          if (failed(comparison) || !comparison->getType().isInteger(1))
            return failure();
          matched = *comparison;
          if (!localMonitor)
            caseGuardCache[key] = matched;
        }
        if (guard.negated)
          matched =
              arith::XOrIOp::create(builder, location, matched, trueValue);
        result = arith::AndIOp::create(builder, location, result, matched);
      }
      return result;
    };
    auto matchedPayload =
        [&](Value matched, const FixedSequenceAge &age,
            SmallVector<Value> input) -> FailureOr<SmallVector<Value>> {
      if (age.matchItems.empty())
        return input;
      Block *update = unit.addBlock();
      Block *next = unit.addBlock();
      for (const LocalState &local : locals)
        next->addArgument(local.type, location);
      cf::CondBranchOp::create(builder, location, matched, update, ValueRange{},
                               next, input);
      unit.setCurrent(update);
      FailureOr<SmallVector<Value>> output =
          applyMatchItems(age.matchItems, input);
      if (failed(output))
        return failure();
      cf::BranchOp::create(builder, location, next, *output);
      unit.setCurrent(next);
      return SmallVector<Value>(next->getArguments());
    };
    std::optional<Value> combinedConsequentTruth;
    auto evaluateConsequentAge =
        [&](size_t consequentIndex, uint64_t age,
            ArrayRef<Value> payload) -> FailureOr<Value> {
      if (combinedBooleanBranching) {
        assert(consequentIndex == 0 && age == 0 &&
               "combined Boolean consequent has one shared age");
        if (combinedConsequentTruth && !localMonitor)
          return *combinedConsequentTruth;
        Value result = falseValue;
        for (const FixedSequence &alternative : consequentAlternatives) {
          FailureOr<Value> matched =
              evaluateAge(alternative.ages.front(), payload);
          if (failed(matched))
            return failure();
          result = arith::OrIOp::create(builder, location, result, *matched);
        }
        combinedConsequentTruth = result;
        return result;
      }
      const FixedSequence &consequent =
          getConsequentAlternative(consequentIndex);
      assert(age < consequent.ages.size() && "consequent age out of range");
      return evaluateAge(consequent.ages[age], payload);
    };
    auto reportWhen = [&](Value condition, bool passed, bool vacuous = false) {
      if (!observable)
        return;
      bool reportedPassed = temporalNegation ? !passed : passed;
      condition = gateActionResult(condition, currentActionState,
                                   reportedPassed, vacuous);
      Block *report = unit.addBlock();
      Block *continuation = unit.addBlock();
      cf::CondBranchOp::create(builder, location, condition, report,
                               ValueRange{}, continuation, ValueRange{});
      unit.setCurrent(report);
      scheduleResult(passed);
      unit.emitBranch(continuation);
      unit.setCurrent(continuation);
    };

    SmallVector<Value> activeAny(antecedentHorizon, falseValue);
    SmallVector<SmallVector<Value>> survives(antecedentAlternatives.size());
    SmallVector<Value> starts(antecedentAlternatives.size(), falseValue);
    SmallVector<Value> terminalMatches(antecedentAlternatives.size(),
                                       falseValue);
    SmallVector<Value> nextAlternativeStates(antecedentAlternatives.size(),
                                             zero);
    SmallVector<SmallVector<Value>> endpoints(antecedentAlternatives.size());
    SmallVector<Value> initialPayload;
    if (localMonitor) {
      FailureOr<SmallVector<Value>> initialized = initializeLocals();
      if (failed(initialized))
        return failure();
      initialPayload = std::move(*initialized);
    }
    for (auto [alternativeIndex, alternative] :
         llvm::enumerate(antecedentAlternatives)) {
      survives[alternativeIndex].resize(alternative.ages.size(), falseValue);
      FailureOr<Value> start =
          evaluateAge(alternative.ages.front(), initialPayload);
      if (failed(start))
        return failure();
      Value started = gateNewAttempt(*start, attemptEnabled);
      starts[alternativeIndex] = started;
      if (Value storage = alternativeStates[alternativeIndex]) {
        Value state =
            sim::SimRefLoadOp::create(builder, location, stateType, storage);
        for (size_t cursor = 1; cursor < alternative.ages.size(); ++cursor) {
          // When carrying locals, read the older source before replacing its
          // value with a payload advanced by the same clock.
          size_t age = localMonitor ? alternative.ages.size() - cursor : cursor;
          Value mask = arith::ConstantOp::create(
              builder, location, stateType,
              builder.getI64IntegerAttr(uint64_t{1} << age));
          Value present = arith::AndIOp::create(builder, location, state, mask);
          Value active = arith::CmpIOp::create(
              builder, location, arith::CmpIPredicate::ne, present, zero);
          activeAny[age] =
              arith::OrIOp::create(builder, location, activeAny[age], active);
          SmallVector<Value> payload =
              localMonitor
                  ? loadLocalCells(antecedentLocals[alternativeIndex][age])
                  : SmallVector<Value>{};
          FailureOr<Value> matches =
              evaluateAge(alternative.ages[age], payload);
          if (failed(matches))
            return failure();
          Value advances =
              arith::AndIOp::create(builder, location, active, *matches);
          survives[alternativeIndex][age] = advances;
          if (localMonitor) {
            FailureOr<SmallVector<Value>> updated = matchedPayload(
                advances, alternative.ages[age], std::move(payload));
            if (failed(updated))
              return failure();
            if (age + 1 == alternative.ages.size())
              endpoints[alternativeIndex] = std::move(*updated);
            else
              storeLocalCells(antecedentLocals[alternativeIndex][age + 1],
                              *updated);
          }
        }
      }
      if (localMonitor) {
        FailureOr<SmallVector<Value>> updated =
            matchedPayload(started, alternative.ages.front(), initialPayload);
        if (failed(updated))
          return failure();
        if (alternative.ages.size() == 1)
          endpoints[alternativeIndex] = std::move(*updated);
        else
          storeLocalCells(antecedentLocals[alternativeIndex][1], *updated);
      }
      terminalMatches[alternativeIndex] =
          alternative.ages.size() == 1 ? started
                                       : survives[alternativeIndex].back();
    }

    struct FirstMatchGroupState {
      SmallVector<FirstMatchGroupComponent, 4> path;
      SmallVector<Value> success;
    };
    SmallVector<FirstMatchGroupState> firstMatchGroups;
    auto getFirstMatchSuccess =
        [&](ArrayRef<FirstMatchGroupComponent> path) -> SmallVector<Value> & {
      for (FirstMatchGroupState &group : firstMatchGroups)
        if (ArrayRef<FirstMatchGroupComponent>(group.path) == path)
          return group.success;
      FirstMatchGroupState group;
      llvm::append_range(group.path, path);
      group.success.assign(antecedentHorizon, falseValue);
      firstMatchGroups.push_back(std::move(group));
      return firstMatchGroups.back().success;
    };
    for (auto [alternativeIndex, alternative] :
         llvm::enumerate(antecedentAlternatives))
      for (const FirstMatchBoundary &boundary :
           alternative.firstMatchBoundaries) {
        SmallVector<Value> &success = getFirstMatchSuccess(boundary.groupPath);
        Value matched = boundary.age == 0
                            ? starts[alternativeIndex]
                            : survives[alternativeIndex][boundary.age];
        success[boundary.age] = arith::OrIOp::create(
            builder, location, success[boundary.age], matched);
      }
    if (!firstMatchGroups.empty())
      sim::set<sim::metadata::FirstMatchPriorityGroups>(
          function, builder.getI64IntegerAttr(firstMatchGroups.size()));

    auto applyFirstMatchPriority = [&](Value enabled, size_t alternativeIndex,
                                       uint64_t age) -> Value {
      for (const FirstMatchBoundary &boundary :
           antecedentAlternatives[alternativeIndex].firstMatchBoundaries) {
        if (boundary.age < age)
          continue;
        Value groupMatched = getFirstMatchSuccess(boundary.groupPath)[age];
        Value selected = falseValue;
        if (boundary.age == age)
          selected = age == 0 ? starts[alternativeIndex]
                              : survives[alternativeIndex][age];
        Value allowed = arith::OrIOp::create(
            builder, location,
            arith::XOrIOp::create(builder, location, groupMatched, trueValue),
            selected);
        enabled = arith::AndIOp::create(builder, location, enabled, allowed);
        sim::mark<sim::metadata::FirstMatchPriority>(enabled.getDefiningOp());
      }
      return enabled;
    };

    for (auto [alternativeIndex, alternative] :
         llvm::enumerate(antecedentAlternatives)) {
      if (alternative.ages.size() == 1)
        continue;
      Value nextState = zero;
      Value enabled = applyFirstMatchPriority(starts[alternativeIndex],
                                              alternativeIndex, 0);
      antecedentPendingNext[0] = arith::OrIOp::create(
          builder, location, antecedentPendingNext[0], enabled);
      Value firstMask = arith::ConstantOp::create(builder, location, stateType,
                                                  builder.getI64IntegerAttr(2));
      nextState = arith::OrIOp::create(
          builder, location, nextState,
          arith::SelectOp::create(builder, location, enabled, firstMask, zero));
      for (uint64_t age = 1; age + 1 < alternative.ages.size(); ++age) {
        enabled = applyFirstMatchPriority(survives[alternativeIndex][age],
                                          alternativeIndex, age);
        antecedentPendingNext[age] = arith::OrIOp::create(
            builder, location, antecedentPendingNext[age], enabled);
        Value nextMask = arith::ConstantOp::create(
            builder, location, stateType,
            builder.getI64IntegerAttr(uint64_t{1} << (age + 1)));
        nextState = arith::OrIOp::create(
            builder, location, nextState,
            arith::SelectOp::create(builder, location, enabled, nextMask,
                                    zero));
      }
      nextAlternativeStates[alternativeIndex] = nextState;
    }

    SmallVector<Value> nextConsequentStates(consequentStates.size(), zero);
    for (size_t channel = 0; channel < antecedentAlternatives.size();
         ++channel) {
      uint64_t antecedentEndAge =
          antecedentAlternatives[channel].ages.size() - 1;
      bool channelNonoverlapped = channelIsNonoverlapped(channel);
      SmallVector<Value> channelActive(sourceAttemptHorizon, falseValue);
      SmallVector<Value> channelSucceeded(sourceAttemptHorizon, falseValue);
      SmallVector<Value> channelPending(sourceAttemptHorizon, falseValue);
      for (size_t consequentIndex = 0;
           consequentIndex < consequentAlternativeCount; ++consequentIndex) {
        size_t stateIndex = consequentStateIndex(channel, consequentIndex);
        if (!consequentStates[stateIndex])
          continue;
        const FixedSequence &consequent =
            getConsequentAlternative(consequentIndex);
        Value state = sim::SimRefLoadOp::create(builder, location, stateType,
                                                consequentStates[stateIndex]);
        uint64_t firstAge = channelNonoverlapped ? 0 : 1;
        for (uint64_t cursor = firstAge; cursor < consequent.ages.size();
             ++cursor) {
          uint64_t age = localMonitor
                             ? consequent.ages.size() - 1 - (cursor - firstAge)
                             : cursor;
          uint64_t sourceAge =
              antecedentEndAge + (channelNonoverlapped ? 1 : 0) + age;
          assert(sourceAge < sourceAttemptHorizon);
          Value mask = arith::ConstantOp::create(
              builder, location, stateType,
              builder.getI64IntegerAttr(uint64_t{1} << age));
          Value present = arith::AndIOp::create(builder, location, state, mask);
          Value active = arith::CmpIOp::create(
              builder, location, arith::CmpIPredicate::ne, present, zero);
          channelActive[sourceAge] = arith::OrIOp::create(
              builder, location, channelActive[sourceAge], active);
          SmallVector<Value> payload =
              localMonitor ? loadLocalCells(consequentLocals[stateIndex][age])
                           : SmallVector<Value>{};
          FailureOr<Value> matches =
              evaluateConsequentAge(consequentIndex, age, payload);
          if (failed(matches))
            return failure();
          Value advances =
              arith::AndIOp::create(builder, location, active, *matches);
          if (localMonitor) {
            FailureOr<SmallVector<Value>> updated = matchedPayload(
                advances, consequent.ages[age], std::move(payload));
            if (failed(updated))
              return failure();
            if (age + 1 < consequent.ages.size())
              storeLocalCells(consequentLocals[stateIndex][age + 1], *updated);
          }
          if (age + 1 == consequent.ages.size()) {
            channelSucceeded[sourceAge] = arith::OrIOp::create(
                builder, location, channelSucceeded[sourceAge], advances);
          } else {
            channelPending[sourceAge] = arith::OrIOp::create(
                builder, location, channelPending[sourceAge], advances);
            Value nextMask = arith::ConstantOp::create(
                builder, location, stateType,
                builder.getI64IntegerAttr(uint64_t{1} << (age + 1)));
            nextConsequentStates[stateIndex] = arith::OrIOp::create(
                builder, location, nextConsequentStates[stateIndex],
                arith::SelectOp::create(builder, location, advances, nextMask,
                                        zero));
          }
        }
      }
      for (uint64_t sourceAge = 0; sourceAge < sourceAttemptHorizon;
           ++sourceAge) {
        consequentChannelSucceeded[channel][sourceAge] =
            channelSucceeded[sourceAge];
        Value channelNotSucceeded = arith::XOrIOp::create(
            builder, location, channelSucceeded[sourceAge], trueValue);
        Value effectivePending = arith::AndIOp::create(
            builder, location, channelPending[sourceAge], channelNotSucceeded);
        consequentActive[sourceAge] =
            arith::OrIOp::create(builder, location, consequentActive[sourceAge],
                                 channelActive[sourceAge]);
        consequentSucceeded[sourceAge] = arith::OrIOp::create(
            builder, location, consequentSucceeded[sourceAge],
            channelSucceeded[sourceAge]);
        consequentPendingNext[sourceAge] = arith::OrIOp::create(
            builder, location, consequentPendingNext[sourceAge],
            effectivePending);
        Value channelResolved = arith::OrIOp::create(
            builder, location, channelSucceeded[sourceAge], effectivePending);
        Value channelFailed = arith::AndIOp::create(
            builder, location, channelActive[sourceAge],
            arith::XOrIOp::create(builder, location, channelResolved,
                                  trueValue));
        consequentFailed[sourceAge] = arith::OrIOp::create(
            builder, location, consequentFailed[sourceAge], channelFailed);
      }
    }

    auto markConsequentTrigger = [&](Operation *operation, size_t channel,
                                     size_t consequentIndex) {
      sim::mark<sim::metadata::BranchingAntecedentConsequentTrigger>(operation);
      sim::set<sim::metadata::BranchingAntecedentChannel>(
          operation, builder.getI64IntegerAttr(channel));
      sim::set<sim::metadata::BranchingConsequentAlternative>(
          operation, builder.getI64IntegerAttr(consequentIndex));
    };
    for (auto [channel, triggered] : llvm::enumerate(terminalMatches)) {
      uint64_t sourceAge = antecedentAlternatives[channel].ages.size() - 1;
      antecedentMatched[sourceAge] = arith::OrIOp::create(
          builder, location, antecedentMatched[sourceAge], triggered);
      if (channelIsNonoverlapped(channel)) {
        consequentPendingNext[sourceAge] = arith::OrIOp::create(
            builder, location, consequentPendingNext[sourceAge], triggered);
        Value firstMask = arith::ConstantOp::create(
            builder, location, stateType, builder.getI64IntegerAttr(1));
        for (size_t consequentIndex = 0;
             consequentIndex < consequentAlternativeCount; ++consequentIndex) {
          size_t stateIndex = consequentStateIndex(channel, consequentIndex);
          if (localMonitor)
            storeLocalCells(consequentLocals[stateIndex][0],
                            endpoints[channel]);
          auto launched = arith::SelectOp::create(builder, location, triggered,
                                                  firstMask, zero);
          markConsequentTrigger(launched, channel, consequentIndex);
          nextConsequentStates[stateIndex] = arith::OrIOp::create(
              builder, location, nextConsequentStates[stateIndex], launched);
        }
        continue;
      }
      Value startSucceeded = falseValue;
      Value startPending = falseValue;
      for (size_t consequentIndex = 0;
           consequentIndex < consequentAlternativeCount; ++consequentIndex) {
        const FixedSequence &consequent =
            getConsequentAlternative(consequentIndex);
        FailureOr<Value> consequentStart =
            evaluateConsequentAge(consequentIndex, 0, endpoints[channel]);
        if (failed(consequentStart))
          return failure();
        Value matches = arith::AndIOp::create(builder, location, triggered,
                                              *consequentStart);
        markConsequentTrigger(matches.getDefiningOp(), channel,
                              consequentIndex);
        if (localMonitor) {
          FailureOr<SmallVector<Value>> updated = matchedPayload(
              matches, consequent.ages.front(), endpoints[channel]);
          if (failed(updated))
            return failure();
          if (consequent.ages.size() > 1)
            storeLocalCells(consequentLocals[consequentStateIndex(
                                channel, consequentIndex)][1],
                            *updated);
        }
        if (consequent.ages.size() == 1) {
          startSucceeded =
              arith::OrIOp::create(builder, location, startSucceeded, matches);
        } else {
          startPending =
              arith::OrIOp::create(builder, location, startPending, matches);
          Value nextMask = arith::ConstantOp::create(
              builder, location, stateType, builder.getI64IntegerAttr(2));
          size_t stateIndex = consequentStateIndex(channel, consequentIndex);
          nextConsequentStates[stateIndex] = arith::OrIOp::create(
              builder, location, nextConsequentStates[stateIndex],
              arith::SelectOp::create(builder, location, matches, nextMask,
                                      zero));
        }
      }
      consequentSucceeded[sourceAge] = arith::OrIOp::create(
          builder, location, consequentSucceeded[sourceAge], startSucceeded);
      consequentChannelSucceeded[channel][sourceAge] = startSucceeded;
      Value startNotSucceeded =
          arith::XOrIOp::create(builder, location, startSucceeded, trueValue);
      startPending = arith::AndIOp::create(builder, location, startPending,
                                           startNotSucceeded);
      consequentPendingNext[sourceAge] = arith::OrIOp::create(
          builder, location, consequentPendingNext[sourceAge], startPending);
      Value startResolved =
          arith::OrIOp::create(builder, location, startSucceeded, startPending);
      Value startFailed = arith::AndIOp::create(
          builder, location, triggered,
          arith::XOrIOp::create(builder, location, startResolved, trueValue));
      consequentFailed[sourceAge] = arith::OrIOp::create(
          builder, location, consequentFailed[sourceAge], startFailed);
    }

    Value priorMatchedState =
        matchedState ? sim::SimRefLoadOp::create(builder, location, stateType,
                                                 matchedState)
                     : zero;
    Value nextMatchedState = zero;
    SmallVector<Value> resultSucceeded(sourceAttemptHorizon, falseValue);
    SmallVector<Value> resultFailed(sourceAttemptHorizon, falseValue);
    SmallVector<Value> resultResolved(sourceAttemptHorizon, falseValue);
    SmallVector<Value> resultVacuous(sourceAttemptHorizon, falseValue);
    for (uint64_t age = 0; age < sourceAttemptHorizon; ++age) {
      Value priorMatched = falseValue;
      if (age != 0) {
        Value mask = arith::ConstantOp::create(
            builder, location, stateType,
            builder.getI64IntegerAttr(uint64_t{1} << age));
        Value present =
            arith::AndIOp::create(builder, location, priorMatchedState, mask);
        priorMatched = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::ne, present, zero);
      }
      Value active = age == 0 ? newAttemptActive : priorMatched;
      if (age < activeAny.size())
        active =
            arith::OrIOp::create(builder, location, active, activeAny[age]);
      active = arith::OrIOp::create(builder, location, active,
                                    consequentActive[age]);
      Value matched = arith::OrIOp::create(builder, location, priorMatched,
                                           antecedentMatched[age]);
      Value pending =
          arith::OrIOp::create(builder, location, antecedentPendingNext[age],
                               consequentPendingNext[age]);
      Value finished =
          arith::XOrIOp::create(builder, location, pending, trueValue);
      Value completed =
          arith::AndIOp::create(builder, location, active, finished);
      Value unmatched =
          arith::XOrIOp::create(builder, location, matched, trueValue);
      Value noAntecedentMatch =
          arith::AndIOp::create(builder, location, completed, unmatched);
      resultVacuous[age] = noAntecedentMatch;
      sim::mark<sim::metadata::BranchingAntecedentVacuity>(
          noAntecedentMatch.getDefiningOp());

      if (followedBy) {
        // Followed-by is existential across all antecedent matches.  The
        // first successful consequent resolves the source attempt; failure is
        // known only when neither antecedent nor consequent can progress.
        resultSucceeded[age] = arith::AndIOp::create(builder, location, active,
                                                     consequentSucceeded[age]);
        Value notSucceeded = arith::XOrIOp::create(
            builder, location, consequentSucceeded[age], trueValue);
        Value matchedCompletion =
            arith::AndIOp::create(builder, location, completed, matched);
        Value matchedFailure = arith::AndIOp::create(
            builder, location, matchedCompletion, notSucceeded);
        resultFailed[age] = arith::OrIOp::create(
            builder, location, noAntecedentMatch, matchedFailure);
      } else {
        // Implication is universal across all antecedent matches.  One failed
        // consequent resolves the source attempt immediately; success is
        // known only after every possible match and obligation has finished.
        resultFailed[age] = arith::AndIOp::create(builder, location, active,
                                                  consequentFailed[age]);
        Value notFailed = arith::XOrIOp::create(
            builder, location, consequentFailed[age], trueValue);
        Value matchedCompletion =
            arith::AndIOp::create(builder, location, completed, matched);
        Value matchedSuccess = arith::AndIOp::create(
            builder, location, matchedCompletion, notFailed);
        resultSucceeded[age] = arith::OrIOp::create(
            builder, location, noAntecedentMatch, matchedSuccess);
      }
      resultSucceeded[age].getDefiningOp()->setAttr(
          followedBy ? sim::metadata::BranchingAntecedentExistentialSuccess::
                           getNameStr()
                     : sim::metadata::BranchingAntecedentUniversalSuccess::
                           getNameStr(),
          builder.getUnitAttr());
      resultFailed[age].getDefiningOp()->setAttr(
          followedBy ? sim::metadata::BranchingAntecedentExistentialFailure::
                           getNameStr()
                     : sim::metadata::BranchingAntecedentUniversalFailure::
                           getNameStr(),
          builder.getUnitAttr());
      resultResolved[age] = arith::OrIOp::create(
          builder, location, resultSucceeded[age], resultFailed[age]);

      if (age + 1 < sourceAttemptHorizon) {
        Value decisive =
            followedBy ? consequentSucceeded[age] : consequentFailed[age];
        Value notDecisive =
            arith::XOrIOp::create(builder, location, decisive, trueValue);
        Value retain = arith::AndIOp::create(
            builder, location, matched,
            arith::AndIOp::create(builder, location, pending, notDecisive));
        Value nextMask = arith::ConstantOp::create(
            builder, location, stateType,
            builder.getI64IntegerAttr(uint64_t{1} << (age + 1)));
        auto retained =
            arith::SelectOp::create(builder, location, retain, nextMask, zero);
        sim::mark<sim::metadata::BranchingAntecedentMatchedHistory>(retained);
        nextMatchedState =
            arith::OrIOp::create(builder, location, nextMatchedState, retained);
      }
    }

    // Several source attempts of different ages may resolve on one clock.
    // Dispatch each once, oldest first, independently of the antecedent
    // alternative or consequent channel that produced the decisive result.
    for (uint64_t age = sourceAttemptHorizon; age-- > 0;) {
      if (shouldScheduleResult(false))
        reportWhen(resultFailed[age], false);
      if (shouldScheduleResult(true)) {
        if (actionControlled && !followedBy) {
          Value nonvacuous = arith::AndIOp::create(
              builder, location, resultSucceeded[age],
              arith::XOrIOp::create(builder, location, resultVacuous[age],
                                    trueValue));
          reportWhen(nonvacuous, true, /*vacuous=*/false);
          reportWhen(resultVacuous[age], true, /*vacuous=*/true);
        } else {
          reportWhen(resultSucceeded[age], true);
        }
      }
    }

    auto clearBitWhen = [&](Value state, uint64_t bit, Value condition,
                            StringRef reason) {
      assert(bit < 64);
      Value keepMask = arith::ConstantOp::create(
          builder, location, stateType,
          builder.getI64IntegerAttr(
              static_cast<int64_t>(~(uint64_t{1} << bit))));
      Value cleared = arith::AndIOp::create(builder, location, state, keepMask);
      cleared.getDefiningOp()->setAttr(reason, builder.getUnitAttr());
      auto selected =
          arith::SelectOp::create(builder, location, condition, cleared, state);
      selected->setAttr(reason, builder.getUnitAttr());
      return selected.getResult();
    };
    auto clearResolvedBit = [&](Value state, uint64_t bit, uint64_t sourceAge) {
      assert(sourceAge < sourceAttemptHorizon);
      return clearBitWhen(
          state, bit, resultResolved[sourceAge],
          sim::metadata::BranchingAntecedentResultCancel::getNameStr());
    };

    for (auto [index, storage] : llvm::enumerate(alternativeStates)) {
      if (!storage)
        continue;
      Value nextState = nextAlternativeStates[index];
      for (uint64_t age = 0;
           age + 1 < antecedentAlternatives[index].ages.size(); ++age)
        nextState = clearResolvedBit(nextState, age + 1, age);
      sim::SimRefStoreOp::create(builder, location, nextState, storage);
    }
    if (matchedState)
      sim::SimRefStoreOp::create(builder, location, nextMatchedState,
                                 matchedState);
    if (consequentNeedsState) {
      for (size_t channel = 0; channel < antecedentAlternatives.size();
           ++channel)
        for (size_t consequentIndex = 0;
             consequentIndex < consequentAlternativeCount; ++consequentIndex) {
          size_t stateIndex = consequentStateIndex(channel, consequentIndex);
          Value storage = consequentStates[stateIndex];
          if (!storage)
            continue;
          Value nextState = nextConsequentStates[stateIndex];
          uint64_t antecedentEndAge =
              antecedentAlternatives[channel].ages.size() - 1;
          bool channelNonoverlapped = channelIsNonoverlapped(channel);
          uint64_t firstBit = channelNonoverlapped ? 0 : 1;
          const FixedSequence &consequent =
              getConsequentAlternative(consequentIndex);
          for (uint64_t bit = firstBit; bit < consequent.ages.size(); ++bit) {
            uint64_t sourceAge =
                antecedentEndAge + (channelNonoverlapped ? 1 : 0) + bit - 1;
            nextState = clearResolvedBit(nextState, bit, sourceAge);
            nextState = clearBitWhen(
                nextState, bit, consequentChannelSucceeded[channel][sourceAge],
                sim::metadata::BranchingConsequentAlternativeCancel::
                    getNameStr());
          }
          sim::SimRefStoreOp::create(builder, location, nextState, storage);
        }
    }
    auto backedge = cf::BranchOp::create(builder, location, wait);
    sim::mark<sim::metadata::BranchingAntecedentBackedge>(backedge);
    return success();
  }

  if (branchingSequence || branchingConsequent) {
    ArrayRef<FixedSequence> alternatives =
        branchingConsequent ? ArrayRef<FixedSequence>(consequentAlternatives)
                            : ArrayRef<FixedSequence>(sequenceAlternatives);
    bool perMatchCover = coverSequence;
    IntegerAttr alternativeCount =
        builder.getI64IntegerAttr(alternatives.size());
    if (branchingConsequent) {
      sim::mark<sim::metadata::BranchingConsequentMonitor>(function);
      sim::set<sim::metadata::BranchingConsequentAlternatives>(
          function, alternativeCount);
    } else {
      sim::mark<sim::metadata::BranchingSequenceMonitor>(function);
      sim::set<sim::metadata::BranchingSequenceAlternatives>(function,
                                                             alternativeCount);
    }
    if (branchingConsequent && nonoverlapped)
      sim::mark<sim::metadata::BranchingConsequentNonoverlapped>(function);
    size_t vacuousAlternatives =
        llvm::count_if(alternatives, [](const FixedSequence &alternative) {
          return alternative.vacuousSuccess;
        });
    if (vacuousAlternatives != 0)
      sim::set<sim::metadata::VacuousSequenceAlternatives>(
          function, builder.getI64IntegerAttr(vacuousAlternatives));
    SmallVector<Value> alternativeStates;
    alternativeStates.reserve(alternatives.size());
    size_t horizon = 0;
    for (const FixedSequence &alternative : alternatives) {
      horizon = std::max(horizon, alternative.ages.size());
      if (alternative.ages.size() == 1 &&
          !(branchingConsequent && nonoverlapped)) {
        alternativeStates.push_back(Value{});
        continue;
      }
      alternativeStates.push_back(sim::SimRefAllocOp::create(
          builder, location,
          sim::RefType::get(function.getContext(), stateType), zero));
    }
    SmallVector<Value> branchingStateStorages;
    for (Value storage : alternativeStates)
      if (storage)
        branchingStateStorages.push_back(storage);
    if (failed(outlineDisableObserver(branchingStateStorages)))
      return failure();
    if (branchingConsequent) {
      // A sequence consequent is weak by default for assert/assume and strong
      // for cover/restrict.  Use the implication as the semantic source when
      // no explicit outer strength/negation already supplied one so the
      // shared finalizer unions alternative words by relative source age.
      if (!endStrengthSource)
        endStrengthSource = implication.getOperation();
      sim::mark<sim::metadata::BranchingConsequentEosCoalescer>(function);
      if (consequentUniformIntrinsicEndStrong)
        sim::set<sim::metadata::BranchingConsequentIntrinsicEosStrength>(
            function, builder.getStringAttr(*consequentUniformIntrinsicEndStrong
                                                ? "strong"
                                                : "weak"));
    }
    if ((branchingSequence || branchingConsequent) &&
        failed(outlineEndOfSimulationReports(
            branchingStateStorages, horizon,
            branchingConsequent && nonoverlapped ? 0 : 1,
            branchingConsequent ? consequentUniformIntrinsicEndStrong
                                : plainEndStrong)))
      return failure();

    Block *wait = unit.addBlock();
    Block *sample = unit.addBlock();
    unit.emitBranch(wait);
    unit.setCurrent(wait);
    if (failed(unit.emitEventSuspend(clock, sample)))
      return failure();
    wait->getTerminator()->setAttr(
        "resume_region",
        sim::EventRegionAttr::get(function.getContext(), monitorResumeRegion));
    unit.setCurrent(sample);
    Value attemptEnabled = queryAttemptEnabledForCoverage();
    emitEvaluationCoverageHit(attemptEnabled);

    if (failed(cancelDisabledSample(wait, branchingStateStorages)))
      return failure();
    if (failed(cancelKilledSample(branchingStateStorages)))
      return failure();

    bool savedSampleAssertionValues = sampleAssertionValues;
    sampleAssertionValues = true;
    Operation *savedSampledClock = activeSampledClock;
    activeSampledClock = clock;
    llvm::scope_exit restoreSampling([&] {
      sampleAssertionValues = savedSampleAssertionValues;
      activeSampledClock = savedSampledClock;
    });

    ensureAttemptEnabled(attemptEnabled);
    Value currentActionState = queryActionState();
    Value falseValue = arith::ConstantOp::create(
        builder, location, builder.getI1Type(), builder.getBoolAttr(false));
    Value trueValue = arith::ConstantOp::create(
        builder, location, builder.getI1Type(), builder.getBoolAttr(true));
    Value newAttemptActive = attemptEnabled ? attemptEnabled : trueValue;
    SmallVector<Value> activeAny(horizon, falseValue);
    SmallVector<Value> successAny(horizon, falseValue);
    SmallVector<Value> nonvacuousSuccessAny(horizon, falseValue);
    SmallVector<Value> vacuousSuccessAny(horizon, falseValue);
    SmallVector<Value> continueAny(horizon, falseValue);
    SmallVector<SmallVector<Value>> survives(alternatives.size());
    SmallVector<Value> starts(alternatives.size(), falseValue);
    SmallVector<Value> nextStates(alternatives.size(), zero);
    llvm::DenseMap<Operation *, Value> predicateCache;
    llvm::DenseMap<std::pair<Operation *, Operation *>, Value> caseGuardCache;
    llvm::DenseMap<Operation *, Value> caseSelectorCache;
    auto evaluateAge = [&](const FixedSequenceAge &age) -> FailureOr<Value> {
      Value result = trueValue;
      auto evaluatePredicate = [&](Operation *predicate) -> FailureOr<Value> {
        Value truth;
        if (auto found = predicateCache.find(predicate);
            found != predicateCache.end()) {
          truth = found->second;
        } else {
          FailureOr<Value> value = unit.lowerExpression(predicate);
          if (failed(value))
            return failure();
          FailureOr<Value> converted =
              unit.truthValue(*value, getSemanticLocation(predicate));
          if (failed(converted))
            return failure();
          truth = *converted;
          predicateCache[predicate] = truth;
        }
        return truth;
      };
      for (Operation *predicate : age.predicates) {
        FailureOr<Value> truth = evaluatePredicate(predicate);
        if (failed(truth))
          return failure();
        result = arith::AndIOp::create(builder, location, result, *truth);
      }
      for (Operation *predicate : age.negatedPredicates) {
        FailureOr<Value> truth = evaluatePredicate(predicate);
        if (failed(truth))
          return failure();
        Value negated =
            arith::XOrIOp::create(builder, location, *truth, trueValue);
        result = arith::AndIOp::create(builder, location, result, negated);
      }
      for (const FixedSequenceAge::CaseGuard &guard : age.caseGuards) {
        std::pair<Operation *, Operation *> key{guard.selector, guard.label};
        Value matched;
        if (auto found = caseGuardCache.find(key);
            found != caseGuardCache.end()) {
          matched = found->second;
        } else {
          Value selector;
          if (auto found = caseSelectorCache.find(guard.selector);
              found != caseSelectorCache.end()) {
            selector = found->second;
          } else {
            FailureOr<Value> loweredSelector =
                unit.lowerExpression(guard.selector);
            if (failed(loweredSelector))
              return failure();
            selector = *loweredSelector;
            caseSelectorCache[guard.selector] = selector;
          }
          FailureOr<Value> comparison = unit.lowerCaseLabel(
              selector, selector.getType(), guard.selector, guard.label,
              semantic::SVCaseCondition::Normal);
          if (failed(comparison) || !(*comparison).getType().isInteger(1))
            return failure();
          matched = *comparison;
          caseGuardCache[key] = matched;
        }
        if (guard.negated)
          matched =
              arith::XOrIOp::create(builder, location, matched, trueValue);
        result = arith::AndIOp::create(builder, location, result, matched);
      }
      return result;
    };

    Value rawAntecedentTrigger = trueValue;
    Value antecedentTrigger = trueValue;
    if (branchingConsequent) {
      FailureOr<Value> trigger = evaluateAge(antecedentSequence.ages.front());
      if (failed(trigger))
        return failure();
      rawAntecedentTrigger = *trigger;
      antecedentTrigger = gateNewAttempt(*trigger, attemptEnabled);
    }

    for (auto [alternativeIndex, alternative] : llvm::enumerate(alternatives)) {
      survives[alternativeIndex].resize(alternative.ages.size(), falseValue);
      uint64_t firstActiveAge = branchingConsequent && nonoverlapped ? 0 : 1;
      if (!(branchingConsequent && nonoverlapped)) {
        FailureOr<Value> start = evaluateAge(alternative.ages.front());
        if (failed(start))
          return failure();
        Value enabled = *start;
        if (branchingConsequent) {
          auto gated = arith::AndIOp::create(builder, location,
                                             antecedentTrigger, enabled);
          sim::mark<sim::metadata::BranchingConsequentTrigger>(gated);
          enabled = gated;
        } else
          enabled = gateNewAttempt(enabled, attemptEnabled);
        starts[alternativeIndex] = enabled;
        if (alternative.ages.size() == 1) {
          successAny[0] =
              arith::OrIOp::create(builder, location, successAny[0], enabled);
          SmallVector<Value> &classified = alternative.vacuousSuccess
                                               ? vacuousSuccessAny
                                               : nonvacuousSuccessAny;
          classified[0] =
              arith::OrIOp::create(builder, location, classified[0], enabled);
        } else
          continueAny[0] =
              arith::OrIOp::create(builder, location, continueAny[0], enabled);
      }

      if (alternative.ages.size() == 1 && firstActiveAge != 0)
        continue;
      Value state = sim::SimRefLoadOp::create(
          builder, location, stateType, alternativeStates[alternativeIndex]);
      for (uint64_t age = firstActiveAge; age < alternative.ages.size();
           ++age) {
        Value mask = arith::ConstantOp::create(
            builder, location, stateType,
            builder.getI64IntegerAttr(uint64_t{1} << age));
        Value presentBits =
            arith::AndIOp::create(builder, location, state, mask);
        Value active = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::ne, presentBits, zero);
        activeAny[age] =
            arith::OrIOp::create(builder, location, activeAny[age], active);
        FailureOr<Value> matches = evaluateAge(alternative.ages[age]);
        if (failed(matches))
          return failure();
        Value advances =
            arith::AndIOp::create(builder, location, active, *matches);
        survives[alternativeIndex][age] = advances;
        if (age + 1 == alternative.ages.size()) {
          successAny[age] = arith::OrIOp::create(builder, location,
                                                 successAny[age], advances);
          SmallVector<Value> &classified = alternative.vacuousSuccess
                                               ? vacuousSuccessAny
                                               : nonvacuousSuccessAny;
          classified[age] = arith::OrIOp::create(builder, location,
                                                 classified[age], advances);
        } else
          continueAny[age] = arith::OrIOp::create(builder, location,
                                                  continueAny[age], advances);
      }
    }

    struct FirstMatchGroupState {
      SmallVector<FirstMatchGroupComponent, 4> path;
      SmallVector<Value> success;
    };
    SmallVector<FirstMatchGroupState> firstMatchGroups;
    auto getFirstMatchSuccess =
        [&](ArrayRef<FirstMatchGroupComponent> path) -> SmallVector<Value> & {
      for (FirstMatchGroupState &group : firstMatchGroups)
        if (ArrayRef<FirstMatchGroupComponent>(group.path) == path)
          return group.success;
      FirstMatchGroupState group;
      llvm::append_range(group.path, path);
      group.success.assign(horizon, falseValue);
      firstMatchGroups.push_back(std::move(group));
      return firstMatchGroups.back().success;
    };
    auto matchAt = [&](size_t alternativeIndex, uint64_t age) -> Value {
      if (branchingConsequent && nonoverlapped)
        return survives[alternativeIndex][age];
      return age == 0 ? starts[alternativeIndex]
                      : survives[alternativeIndex][age];
    };
    for (auto [alternativeIndex, alternative] : llvm::enumerate(alternatives)) {
      for (const FirstMatchBoundary &boundary :
           alternative.firstMatchBoundaries) {
        SmallVector<Value> &success = getFirstMatchSuccess(boundary.groupPath);
        Value matched = matchAt(alternativeIndex, boundary.age);
        success[boundary.age] = arith::OrIOp::create(
            builder, location, success[boundary.age], matched);
      }
    }
    if (!firstMatchGroups.empty())
      sim::set<sim::metadata::FirstMatchPriorityGroups>(
          function, builder.getI64IntegerAttr(firstMatchGroups.size()));

    auto applyFirstMatchPriority = [&](Value enabled, size_t alternativeIndex,
                                       uint64_t age) -> Value {
      const FixedSequence &alternative = alternatives[alternativeIndex];
      for (const FirstMatchBoundary &boundary :
           alternative.firstMatchBoundaries) {
        if (boundary.age < age)
          continue;
        Value groupMatched = getFirstMatchSuccess(boundary.groupPath)[age];
        Value selected = falseValue;
        if (boundary.age == age)
          selected = matchAt(alternativeIndex, age);
        Value allowed = arith::OrIOp::create(
            builder, location,
            arith::XOrIOp::create(builder, location, groupMatched, trueValue),
            selected);
        auto gated = arith::AndIOp::create(builder, location, enabled, allowed);
        sim::mark<sim::metadata::FirstMatchPriority>(gated);
        enabled = gated;
      }
      return enabled;
    };

    for (auto [alternativeIndex, alternative] : llvm::enumerate(alternatives)) {
      if (branchingConsequent && nonoverlapped) {
        Value firstMask = arith::ConstantOp::create(
            builder, location, stateType, builder.getI64IntegerAttr(1));
        auto launch = arith::SelectOp::create(
            builder, location, antecedentTrigger, firstMask, zero);
        sim::mark<sim::metadata::BranchingConsequentTrigger>(launch);
        Value nextState = launch;
        for (uint64_t age = 0; age + 1 < alternative.ages.size(); ++age) {
          Value enabled = applyFirstMatchPriority(
              survives[alternativeIndex][age], alternativeIndex, age);
          if (!perMatchCover)
            enabled = arith::AndIOp::create(
                builder, location, enabled,
                arith::XOrIOp::create(builder, location, successAny[age],
                                      trueValue));
          Value nextMask = arith::ConstantOp::create(
              builder, location, stateType,
              builder.getI64IntegerAttr(uint64_t{1} << (age + 1)));
          nextState = arith::OrIOp::create(
              builder, location, nextState,
              arith::SelectOp::create(builder, location, enabled, nextMask,
                                      zero));
        }
        nextStates[alternativeIndex] = nextState;
        continue;
      }
      if (alternative.ages.size() == 1)
        continue;
      Value nextState = zero;
      Value startEnabled = applyFirstMatchPriority(starts[alternativeIndex],
                                                   alternativeIndex, 0);
      if (!perMatchCover)
        startEnabled = arith::AndIOp::create(
            builder, location, startEnabled,
            arith::XOrIOp::create(builder, location, successAny[0], trueValue));
      Value firstMask = arith::ConstantOp::create(builder, location, stateType,
                                                  builder.getI64IntegerAttr(2));
      nextState = arith::OrIOp::create(
          builder, location, nextState,
          arith::SelectOp::create(builder, location, startEnabled, firstMask,
                                  zero));
      for (uint64_t age = 1; age + 1 < alternative.ages.size(); ++age) {
        Value enabled = applyFirstMatchPriority(survives[alternativeIndex][age],
                                                alternativeIndex, age);
        if (!perMatchCover)
          enabled = arith::AndIOp::create(
              builder, location, enabled,
              arith::XOrIOp::create(builder, location, successAny[age],
                                    trueValue));
        Value nextMask = arith::ConstantOp::create(
            builder, location, stateType,
            builder.getI64IntegerAttr(uint64_t{1} << (age + 1)));
        nextState = arith::OrIOp::create(
            builder, location, nextState,
            arith::SelectOp::create(builder, location, enabled, nextMask,
                                    zero));
      }
      nextStates[alternativeIndex] = nextState;
    }

    auto reportWhen = [&](Value condition, bool passed, bool vacuous = false) {
      if (!observable)
        return;
      bool reportedPassed = temporalNegation ? !passed : passed;
      condition = gateActionResult(condition, currentActionState,
                                   reportedPassed, vacuous);
      Block *report = unit.addBlock();
      Block *continuation = unit.addBlock();
      cf::CondBranchOp::create(builder, location, condition, report,
                               ValueRange{}, continuation, ValueRange{});
      unit.setCurrent(report);
      scheduleResult(passed);
      unit.emitBranch(continuation);
      unit.setCurrent(continuation);
    };
    if (perMatchCover) {
      sim::mark<sim::metadata::CoverSequencePerMatch>(function);
      for (auto [alternativeIndex, alternative] :
           llvm::enumerate(alternatives)) {
        Value matched = alternative.ages.size() == 1
                            ? starts[alternativeIndex]
                            : survives[alternativeIndex].back();
        reportWhen(matched, true, alternative.vacuousSuccess);
      }
    } else {
      if (branchingConsequent && shouldScheduleResult(!followedBy)) {
        Value noAntecedent = arith::XOrIOp::create(
            builder, location, rawAntecedentTrigger, trueValue);
        noAntecedent = gateNewAttempt(noAntecedent, attemptEnabled);
        reportWhen(noAntecedent, !followedBy, /*vacuous=*/true);
      }
      for (size_t age = 1; age < horizon; ++age) {
        reportWhen(successAny[age], true);
        Value finished = arith::OrIOp::create(
            builder, location, successAny[age], continueAny[age]);
        Value failedAttempt = arith::AndIOp::create(
            builder, location, activeAny[age],
            arith::XOrIOp::create(builder, location, finished, trueValue));
        reportWhen(failedAttempt, false);
      }
      if (actionControlled) {
        reportWhen(nonvacuousSuccessAny[0], true,
                   /*vacuous=*/false);
        Value onlyVacuous = arith::AndIOp::create(
            builder, location, vacuousSuccessAny[0],
            arith::XOrIOp::create(builder, location, nonvacuousSuccessAny[0],
                                  trueValue));
        reportWhen(onlyVacuous, true, /*vacuous=*/true);
      } else {
        reportWhen(successAny[0], true);
      }
      Value startFinished = arith::OrIOp::create(builder, location,
                                                 successAny[0], continueAny[0]);
      Value startActive =
          branchingConsequent
              ? (nonoverlapped ? activeAny[0] : antecedentTrigger)
              : newAttemptActive;
      Value startFailed = arith::AndIOp::create(
          builder, location, startActive,
          arith::XOrIOp::create(builder, location, startFinished, trueValue));
      reportWhen(startFailed, false);
    }

    for (auto [state, nextState] :
         llvm::zip_equal(alternativeStates, nextStates))
      if (state)
        sim::SimRefStoreOp::create(builder, location, nextState, state);
    auto backedge = cf::BranchOp::create(builder, location, wait);
    if (branchingConsequent)
      sim::mark<sim::metadata::BranchingConsequentBackedge>(backedge);
    return success();
  }

  if (localMonitor) {
    if (failed(prepareAssertionLocals()))
      return failure();
    llvm::SaveAndRestore<bool> conditional(conditionalAssertionEvaluation,
                                           true);
    // A deterministic fixed sequence has at most one live attempt at each
    // age. Keep one typed cell per (local, consequent age) and per live
    // antecedent age after age zero. Processing ages from oldest to youngest
    // below prevents a newly advanced value from overwriting the value
    // consumed by an older attempt in the same Observed region.
    size_t consequentLocalAgeCount = sequence.ages.size();
    size_t antecedentLocalAgeCount =
        implication ? antecedentSequence.ages.size() - 1 : 0;
    size_t localAgeCount = consequentLocalAgeCount + antecedentLocalAgeCount;
    auto antecedentLocalAge = [&](uint64_t age) {
      assert(implication && age > 0 && age < antecedentSequence.ages.size());
      return consequentLocalAgeCount + age - 1;
    };
    SmallVector<SmallVector<Value>> ageLocals(locals.size());
    for (auto [local, cells] : llvm::zip_equal(locals, ageLocals)) {
      Value initial = createDefaultValue(builder, location, local.type);
      if (!initial)
        return emitError(location)
                   << "cannot materialize assertion local type " << local.type,
               failure();
      for (size_t age = 0; age < localAgeCount; ++age)
        cells.push_back(sim::SimRefAllocOp::create(
            builder, location,
            sim::RefType::get(function.getContext(), local.type), initial));
    }

    auto loadLocals = [&](uint64_t age) {
      SmallVector<Value> result;
      for (auto [local, cells] : llvm::zip_equal(locals, ageLocals))
        result.push_back(sim::SimRefLoadOp::create(builder, location,
                                                   local.type, cells[age]));
      return result;
    };
    auto storeLocals = [&](uint64_t age, ArrayRef<Value> localValues) {
      for (auto [cells, value] : llvm::zip_equal(ageLocals, localValues))
        sim::SimRefStoreOp::create(builder, location, value, cells[age]);
    };
    auto evaluatePredicates =
        [&](const FixedSequenceAge &age,
            ArrayRef<Value> localValues) -> FailureOr<Value> {
      bindLocals(localValues);
      Value result = arith::ConstantOp::create(
          builder, location, builder.getI1Type(), builder.getBoolAttr(true));
      auto evaluatePredicate = [&](Operation *predicate) -> FailureOr<Value> {
        FailureOr<Value> value = unit.lowerExpression(predicate);
        if (failed(value))
          return failure();
        return unit.truthValue(*value, getSemanticLocation(predicate));
      };
      for (Operation *predicate : age.predicates) {
        FailureOr<Value> truth = evaluatePredicate(predicate);
        if (failed(truth))
          return failure();
        result = arith::AndIOp::create(builder, location, result, *truth);
      }
      for (Operation *predicate : age.negatedPredicates) {
        FailureOr<Value> truth = evaluatePredicate(predicate);
        if (failed(truth))
          return failure();
        Value negated = arith::XOrIOp::create(
            builder, location, *truth,
            arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                      builder.getBoolAttr(true)));
        result = arith::AndIOp::create(builder, location, result, negated);
      }
      return result;
    };
    // The action state ($assertvacuousoff, $assertpassoff, $assertfailoff of
    // IEEE 1800-2023 20.11) read at the sampling tick; it gates each report by
    // class.
    Value localActionState;
    auto reportFailure = [&](Value enabled, Value matches) -> LogicalResult {
      Value fails = arith::AndIOp::create(
          builder, location, enabled,
          arith::XOrIOp::create(
              builder, location, matches,
              arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                        builder.getBoolAttr(true))));
      fails = gateActionResult(fails, localActionState, /*reportedPassed=*/false,
                               /*vacuous=*/false);
      if (!observable)
        return success();
      Block *report = unit.addBlock();
      Block *continuation = unit.addBlock();
      cf::CondBranchOp::create(builder, location, fails, report, ValueRange{},
                               continuation, ValueRange{});
      unit.setCurrent(report);
      scheduleResult(false);
      unit.emitBranch(continuation);
      unit.setCurrent(continuation);
      return success();
    };
    auto reportSuccess = [&] {
      if (!localActionState) {
        scheduleResult(true);
        return;
      }
      // A match of the attempt's sequence is a nonvacuous pass (16.14.8).
      Value permitted = gateActionResult(
          arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                    builder.getBoolAttr(true)),
          localActionState, /*reportedPassed=*/true, /*vacuous=*/false);
      Block *report = unit.addBlock();
      Block *continuation = unit.addBlock();
      cf::CondBranchOp::create(builder, location, permitted, report,
                               ValueRange{}, continuation, ValueRange{});
      unit.setCurrent(report);
      scheduleResult(true);
      unit.emitBranch(continuation);
      unit.setCurrent(continuation);
    };
    auto reportAntecedentFailure = [&](Value enabled,
                                       Value matches) -> LogicalResult {
      if (!shouldScheduleResult(!followedBy))
        return success();
      Value fails = arith::AndIOp::create(
          builder, location, enabled,
          arith::XOrIOp::create(
              builder, location, matches,
              arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                        builder.getBoolAttr(true))));
      sim::mark<sim::metadata::ImplicationAntecedentFailure>(
          fails.getDefiningOp());
      fails = gateActionResult(fails, localActionState,
                               /*reportedPassed=*/!followedBy,
                               /*vacuous=*/!followedBy);
      if (!observable)
        return success();
      Block *report = unit.addBlock();
      Block *continuation = unit.addBlock();
      cf::CondBranchOp::create(builder, location, fails, report, ValueRange{},
                               continuation, ValueRange{});
      unit.setCurrent(report);
      scheduleResult(!followedBy);
      unit.emitBranch(continuation);
      unit.setCurrent(continuation);
      return success();
    };

    Block *wait = unit.addBlock();
    Block *sample = unit.addBlock();
    unit.emitBranch(wait);
    unit.setCurrent(wait);
    if (failed(unit.emitEventSuspend(clock, sample)))
      return failure();
    wait->getTerminator()->setAttr(
        "resume_region",
        sim::EventRegionAttr::get(function.getContext(), monitorResumeRegion));
    unit.setCurrent(sample);
    Value attemptEnabled = queryAttemptEnabledForCoverage();
    emitEvaluationCoverageHit(attemptEnabled);
    localActionState = queryActionState();
    Value state;
    if (!killEpochStorage)
      state = stateStorage ? sim::SimRefLoadOp::create(builder, location,
                                                       stateType, stateStorage)
                           : zero;
    if (failed(cancelDisabledSample(wait, fixedStateStorages)))
      return failure();
    if (failed(cancelKilledSample(fixedStateStorages)))
      return failure();
    if (killEpochStorage)
      state = stateStorage ? sim::SimRefLoadOp::create(builder, location,
                                                       stateType, stateStorage)
                           : zero;

    bool savedSampleAssertionValues = sampleAssertionValues;
    sampleAssertionValues = true;
    Operation *savedSampledClock = activeSampledClock;
    activeSampledClock = clock;
    llvm::scope_exit restoreSampling([&] {
      sampleAssertionValues = savedSampleAssertionValues;
      activeSampledClock = savedSampledClock;
    });

    Value nextState = zero;
    auto launchConsequent = [&](Value triggered, SmallVector<Value> localValues,
                                Value baseState) -> FailureOr<Value> {
      if (nonoverlapped) {
        storeLocals(0, localValues);
        Value startMask = arith::ConstantOp::create(
            builder, location, stateType, builder.getI64IntegerAttr(1));
        Value started = arith::SelectOp::create(builder, location, triggered,
                                                startMask, zero);
        return arith::OrIOp::create(builder, location, baseState, started)
            .getResult();
      }

      FailureOr<Value> first =
          evaluatePredicates(sequence.ages.front(), localValues);
      if (failed(first) || failed(reportFailure(triggered, *first)))
        return failure();
      Value matched =
          arith::AndIOp::create(builder, location, triggered, *first);
      Block *firstMatched = unit.addBlock();
      Block *afterFirst = unit.addBlock();
      afterFirst->addArgument(stateType, location);
      cf::CondBranchOp::create(builder, location, matched, firstMatched,
                               ValueRange{}, afterFirst, ValueRange{baseState});
      unit.setCurrent(firstMatched);
      FailureOr<SmallVector<Value>> updated =
          applyMatchItems(sequence.ages.front().matchItems, localValues);
      if (failed(updated))
        return failure();
      Value matchedState = baseState;
      if (sequence.ages.size() == 1) {
        reportSuccess();
      } else {
        storeLocals(1, *updated);
        Value nextMask = arith::ConstantOp::create(
            builder, location, stateType, builder.getI64IntegerAttr(2));
        matchedState =
            arith::OrIOp::create(builder, location, baseState, nextMask);
      }
      cf::BranchOp::create(builder, location, afterFirst,
                           ValueRange{matchedState});
      unit.setCurrent(afterFirst);
      return afterFirst->getArgument(0);
    };

    uint64_t firstActiveAge = implication && nonoverlapped ? 0 : 1;
    for (uint64_t cursor = sequence.ages.size(); cursor-- > firstActiveAge;) {
      uint64_t age = cursor;
      Value mask = arith::ConstantOp::create(
          builder, location, stateType,
          builder.getI64IntegerAttr(uint64_t{1} << age));
      Value presentBits = arith::AndIOp::create(builder, location, state, mask);
      Value active = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ne, presentBits, zero);
      SmallVector<Value> ageLocals = loadLocals(age);
      FailureOr<Value> matches =
          evaluatePredicates(sequence.ages[age], ageLocals);
      if (failed(matches) || failed(reportFailure(active, *matches)))
        return failure();
      Value advances =
          arith::AndIOp::create(builder, location, active, *matches);
      Block *matched = unit.addBlock();
      Block *continued = unit.addBlock();
      cf::CondBranchOp::create(builder, location, advances, matched,
                               ValueRange{}, continued, ValueRange{});
      unit.setCurrent(matched);
      FailureOr<SmallVector<Value>> updated =
          applyMatchItems(sequence.ages[age].matchItems, ageLocals);
      if (failed(updated))
        return failure();
      if (age + 1 == sequence.ages.size())
        reportSuccess();
      else
        storeLocals(age + 1, *updated);
      unit.emitBranch(continued);
      unit.setCurrent(continued);
      if (age + 1 != sequence.ages.size()) {
        Value nextMask = arith::ConstantOp::create(
            builder, location, stateType,
            builder.getI64IntegerAttr(uint64_t{1} << (age + 1)));
        Value advancedBit = arith::SelectOp::create(builder, location, advances,
                                                    nextMask, zero);
        nextState =
            arith::OrIOp::create(builder, location, nextState, advancedBit);
      }
    }

    // Antecedent attempts use the high portion of the same state word as the
    // ordinary deterministic monitor. Local values travel in parallel typed
    // cells. Process the oldest antecedent first so a same-clock terminal can
    // launch the consequent without clobbering an older consequent attempt.
    if (implication && antecedentSequence.ages.size() > 1) {
      uint64_t antecedentBase = sequence.ages.size();
      for (uint64_t cursor = antecedentSequence.ages.size(); cursor-- > 1;) {
        uint64_t age = cursor;
        Value mask = arith::ConstantOp::create(
            builder, location, stateType,
            builder.getI64IntegerAttr(uint64_t{1} << (antecedentBase + age)));
        Value presentBits =
            arith::AndIOp::create(builder, location, state, mask);
        Value active = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::ne, presentBits, zero);
        SmallVector<Value> ageLocals = loadLocals(antecedentLocalAge(age));
        FailureOr<Value> matches =
            evaluatePredicates(antecedentSequence.ages[age], ageLocals);
        if (failed(matches) ||
            failed(reportAntecedentFailure(active, *matches)))
          return failure();
        Value advances =
            arith::AndIOp::create(builder, location, active, *matches);
        sim::mark<sim::metadata::ImplicationAntecedent>(
            advances.getDefiningOp());
        Block *matched = unit.addBlock();
        Block *continued = unit.addBlock();
        continued->addArgument(stateType, location);
        cf::CondBranchOp::create(builder, location, advances, matched,
                                 ValueRange{}, continued,
                                 ValueRange{nextState});
        unit.setCurrent(matched);
        FailureOr<SmallVector<Value>> updated =
            applyMatchItems(antecedentSequence.ages[age].matchItems, ageLocals);
        if (failed(updated))
          return failure();
        Value advancedState = nextState;
        if (age + 1 == antecedentSequence.ages.size()) {
          FailureOr<Value> launched =
              launchConsequent(advances, *updated, nextState);
          if (failed(launched))
            return failure();
          advancedState = *launched;
        } else {
          storeLocals(antecedentLocalAge(age + 1), *updated);
          Value nextMask = arith::ConstantOp::create(
              builder, location, stateType,
              builder.getI64IntegerAttr(uint64_t{1}
                                        << (antecedentBase + age + 1)));
          advancedState =
              arith::OrIOp::create(builder, location, nextState, nextMask);
        }
        cf::BranchOp::create(builder, location, continued,
                             ValueRange{advancedState});
        unit.setCurrent(continued);
        nextState = continued->getArgument(0);
      }
    }

    Block *afterStart = unit.addBlock();
    afterStart->addArgument(stateType, location);
    ensureAttemptEnabled(attemptEnabled);
    if (attemptEnabled) {
      Block *evaluateStart = unit.addBlock();
      cf::CondBranchOp::create(builder, location, attemptEnabled, evaluateStart,
                               ValueRange{}, afterStart, ValueRange{nextState});
      unit.setCurrent(evaluateStart);
    }

    FailureOr<SmallVector<Value>> initialLocals = initializeLocals();
    if (failed(initialLocals))
      return failure();
    FailureOr<Value> starts =
        implication ? evaluatePredicates(antecedentSequence.ages.front(),
                                         *initialLocals)
                    : evaluatePredicates(sequence.ages.front(), *initialLocals);
    if (failed(starts))
      return failure();
    Value one = arith::ConstantOp::create(
        builder, location, builder.getI1Type(), builder.getBoolAttr(true));
    if ((!implication && failed(reportFailure(one, *starts))) ||
        (implication && failed(reportAntecedentFailure(one, *starts))))
      return failure();

    Block *startMatched = unit.addBlock();
    cf::CondBranchOp::create(builder, location, *starts, startMatched,
                             ValueRange{}, afterStart, ValueRange{nextState});
    unit.setCurrent(startMatched);
    SmallVector<Value> startLocals = *initialLocals;
    if (implication) {
      FailureOr<SmallVector<Value>> updated = applyMatchItems(
          antecedentSequence.ages.front().matchItems, startLocals);
      if (failed(updated))
        return failure();
      startLocals = std::move(*updated);
    }
    Value startedState = nextState;
    if (implication && antecedentSequence.ages.size() > 1) {
      storeLocals(antecedentLocalAge(1), startLocals);
      uint64_t antecedentBit = sequence.ages.size() + 1;
      Value startMask = arith::ConstantOp::create(
          builder, location, stateType,
          builder.getI64IntegerAttr(uint64_t{1} << antecedentBit));
      startedState =
          arith::OrIOp::create(builder, location, nextState, startMask);
    } else if (implication) {
      FailureOr<Value> launched =
          launchConsequent(*starts, startLocals, nextState);
      if (failed(launched))
        return failure();
      startedState = *launched;
    } else {
      FailureOr<SmallVector<Value>> updated =
          applyMatchItems(sequence.ages.front().matchItems, startLocals);
      if (failed(updated))
        return failure();
      if (sequence.ages.size() == 1) {
        reportSuccess();
      } else {
        storeLocals(1, *updated);
        Value nextMask = arith::ConstantOp::create(
            builder, location, stateType, builder.getI64IntegerAttr(2));
        startedState =
            arith::OrIOp::create(builder, location, nextState, nextMask);
      }
    }
    cf::BranchOp::create(builder, location, afterStart,
                         ValueRange{startedState});
    unit.setCurrent(afterStart);
    nextState = afterStart->getArgument(0);
    if (stateStorage)
      sim::SimRefStoreOp::create(builder, location, nextState, stateStorage);
    cf::BranchOp::create(builder, location, wait);
    return success();
  }

  Block *wait = unit.addBlock();
  Block *sample = unit.addBlock();
  unit.emitBranch(wait);
  unit.setCurrent(wait);
  if (failed(unit.emitEventSuspend(clock, sample)))
    return failure();
  // The clock occurrence samples in Preponed; bounded evaluation and monitor
  // bookkeeping resume in Observed.
  wait->getTerminator()->setAttr(
      "resume_region",
      sim::EventRegionAttr::get(function.getContext(), monitorResumeRegion));
  unit.setCurrent(sample);
  Value attemptEnabled = queryAttemptEnabledForCoverage();
  emitEvaluationCoverageHit(attemptEnabled);
  Value state = zero;
  if (stateStorage && !killEpochStorage)
    state =
        sim::SimRefLoadOp::create(builder, location, stateType, stateStorage);
  if (failed(cancelDisabledSample(wait, fixedStateStorages)))
    return failure();
  if (failed(cancelKilledSample(fixedStateStorages)))
    return failure();
  if (stateStorage && killEpochStorage)
    state =
        sim::SimRefLoadOp::create(builder, location, stateType, stateStorage);

  bool savedSampleAssertionValues = sampleAssertionValues;
  sampleAssertionValues = true;
  Operation *savedSampledClock = activeSampledClock;
  activeSampledClock = clock;
  llvm::scope_exit restoreSampling([&] {
    sampleAssertionValues = savedSampleAssertionValues;
    activeSampledClock = savedSampledClock;
  });

  ensureAttemptEnabled(attemptEnabled);
  Value currentActionState = queryActionState();
  SmallVector<Value, 3> capturedActionStates;
  SmallVector<Value, 3> nextCapturedActionStates;
  capturedActionStates.reserve(attemptActionStateStorages.size());
  nextCapturedActionStates.reserve(attemptActionStateStorages.size());
  for (Value storage : attemptActionStateStorages) {
    Value captured =
        sim::SimRefLoadOp::create(builder, location, stateType, storage);
    sim::mark<sim::metadata::ConcurrentAttemptActionStateLoad>(
        captured.getDefiningOp());
    capturedActionStates.push_back(captured);
    nextCapturedActionStates.push_back(zero);
  }
  auto actionClassIndex = [](bool reportedPassed, bool vacuous) -> unsigned {
    return reportedPassed ? (vacuous ? 1u : 0u) : 2u;
  };
  auto capturedActionPermission = [&](unsigned actionClass,
                                      uint64_t age) -> Value {
    if (capturedActionStates.empty())
      return {};
    Value mask = arith::ConstantOp::create(
        builder, location, stateType,
        builder.getI64IntegerAttr(uint64_t{1} << age));
    Value bits = arith::AndIOp::create(builder, location,
                                       capturedActionStates[actionClass], mask);
    return arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                 bits, zero);
  };
  SmallVector<Value, 3> currentActionPermissions;
  if (!attemptActionStateStorages.empty()) {
    assert(currentActionState && "captured action state requires a query");
    currentActionPermissions.reserve(3);
    for (int32_t mask : {1, 2, 4}) {
      Value selected = arith::AndIOp::create(
          builder, location, currentActionState,
          arith::ConstantOp::create(builder, location, builder.getI32Type(),
                                    builder.getI32IntegerAttr(mask)));
      currentActionPermissions.push_back(arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ne, selected,
          arith::ConstantOp::create(builder, location, builder.getI32Type(),
                                    builder.getI32IntegerAttr(0))));
    }
  }
  auto routeCapturedAction = [&](Value advances, uint64_t sourceAge,
                                 uint64_t targetAge) {
    if (capturedActionStates.empty())
      return;
    Value targetMask = arith::ConstantOp::create(
        builder, location, stateType,
        builder.getI64IntegerAttr(uint64_t{1} << targetAge));
    for (unsigned actionClass = 0; actionClass != 3; ++actionClass) {
      Value permitted = capturedActionPermission(actionClass, sourceAge);
      Value carries =
          arith::AndIOp::create(builder, location, advances, permitted);
      Value carriedBit =
          arith::SelectOp::create(builder, location, carries, targetMask, zero);
      sim::set<sim::metadata::ConcurrentAttemptActionStateNext>(
          carriedBit.getDefiningOp(), builder.getI64IntegerAttr(actionClass));
      nextCapturedActionStates[actionClass] = arith::OrIOp::create(
          builder, location, nextCapturedActionStates[actionClass], carriedBit);
    }
  };
  auto startCapturedAction = [&](Value starts, uint64_t targetAge) {
    if (currentActionPermissions.empty())
      return;
    Value targetMask = arith::ConstantOp::create(
        builder, location, stateType,
        builder.getI64IntegerAttr(uint64_t{1} << targetAge));
    for (unsigned actionClass = 0; actionClass != 3; ++actionClass) {
      Value carries = arith::AndIOp::create(
          builder, location, starts, currentActionPermissions[actionClass]);
      Value carriedBit =
          arith::SelectOp::create(builder, location, carries, targetMask, zero);
      sim::set<sim::metadata::ConcurrentAttemptActionStateNext>(
          carriedBit.getDefiningOp(), builder.getI64IntegerAttr(actionClass));
      nextCapturedActionStates[actionClass] = arith::OrIOp::create(
          builder, location, nextCapturedActionStates[actionClass], carriedBit);
    }
  };
  llvm::DenseMap<Operation *, Value> predicateCache;
  auto conditionalResult = [&](Value condition, bool passed,
                               bool alreadyReported = false,
                               bool vacuous = false,
                               std::optional<uint64_t> capturedActionAge =
                                   std::nullopt) -> LogicalResult {
    if (!observable)
      return success();
    bool reportedPassed =
        alreadyReported ? passed : (temporalNegation ? !passed : passed);
    if (capturedActionAge && !capturedActionStates.empty()) {
      Value permitted = capturedActionPermission(
          actionClassIndex(reportedPassed, vacuous), *capturedActionAge);
      condition =
          gateActionPermission(condition, permitted, reportedPassed, vacuous);
    } else {
      condition = gateActionResult(condition, currentActionState,
                                   reportedPassed, vacuous);
    }
    Block *report = unit.addBlock();
    Block *continuation = unit.addBlock();
    cf::CondBranchOp::create(builder, location, condition, report, ValueRange{},
                             continuation, ValueRange{});
    unit.setCurrent(report);
    if (alreadyReported)
      scheduleReportedResult(passed);
    else
      scheduleResult(passed);
    unit.emitBranch(continuation);
    unit.setCurrent(continuation);
    return success();
  };
  auto evaluateAge = [&](const FixedSequenceAge &age) -> FailureOr<Value> {
    Value result = arith::ConstantOp::create(
        builder, location, builder.getI1Type(), builder.getBoolAttr(true));
    auto evaluatePredicate = [&](Operation *predicate) -> FailureOr<Value> {
      Value truth;
      auto found = predicateCache.find(predicate);
      if (found != predicateCache.end()) {
        truth = found->second;
      } else {
        FailureOr<Value> value = unit.lowerExpression(predicate);
        if (failed(value))
          return failure();
        FailureOr<Value> converted =
            unit.truthValue(*value, getSemanticLocation(predicate));
        if (failed(converted))
          return failure();
        truth = *converted;
        predicateCache[predicate] = truth;
      }
      return truth;
    };
    for (Operation *predicate : age.predicates) {
      FailureOr<Value> truth = evaluatePredicate(predicate);
      if (failed(truth))
        return failure();
      result = arith::AndIOp::create(builder, location, result, *truth);
    }
    for (Operation *predicate : age.negatedPredicates) {
      FailureOr<Value> truth = evaluatePredicate(predicate);
      if (failed(truth))
        return failure();
      Value negated = arith::XOrIOp::create(
          builder, location, *truth,
          arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                    builder.getBoolAttr(true)));
      result = arith::AndIOp::create(builder, location, result, negated);
    }
    return result;
  };

  if (abort) {
    // All four abort operators use the ordinary assertion-sampled value of
    // their Boolean condition. Async versus sync controls whether additional
    // time slots are observed, not the value domain at a property clock.
    FailureOr<Value> condition = unit.lowerExpression(abortCondition);
    if (failed(condition))
      return failure();
    FailureOr<Value> sampled =
        unit.truthValue(*condition, getSemanticLocation(abortCondition));
    if (failed(sampled))
      return failure();
    Value aborts = *sampled;
    bool accepted =
        abort.getAction() == semantic::SVAssertionAbortAction::Accept;
    bool reportedPassed = temporalNegationOutsideAbort ? !accepted : accepted;
    Block *aborted = unit.addBlock();
    Block *evaluate = unit.addBlock();
    cf::CondBranchOp::create(builder, location, aborts, aborted, ValueRange{},
                             evaluate, ValueRange{});
    unit.setCurrent(aborted);
    // Every live state bit represents one independent property attempt. Abort
    // each exactly once, then include the attempt that starts on this clock.
    // The abort result is vacuous and an enclosing temporal negation flips
    // its truth. Cover-property pass actions execute for every resulting
    // success, including the attempt starting now.
    if (shouldScheduleReportedResult(reportedPassed)) {
      for (uint64_t age = 1; age < sequence.ages.size(); ++age) {
        Value mask = arith::ConstantOp::create(
            builder, location, stateType,
            builder.getI64IntegerAttr(uint64_t{1} << age));
        Value presentBits =
            arith::AndIOp::create(builder, location, state, mask);
        Value active = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::ne, presentBits, zero);
        if (failed(conditionalResult(active, reportedPassed,
                                     /*alreadyReported=*/true,
                                     /*vacuous=*/true)))
          return failure();
      }
      Value current =
          attemptEnabled ? attemptEnabled
                         : arith::ConstantOp::create(builder, location,
                                                     builder.getI1Type(),
                                                     builder.getBoolAttr(true));
      if (failed(conditionalResult(current, reportedPassed,
                                   /*alreadyReported=*/true,
                                   /*vacuous=*/true)))
        return failure();
    }
    if (stateStorage)
      sim::SimRefStoreOp::create(builder, location, zero, stateStorage);
    cf::BranchOp::create(builder, location, wait);
    unit.setCurrent(evaluate);
  }

  Value nextState = zero;
  uint64_t firstActiveAge = implication && nonoverlapped ? 0 : 1;
  for (uint64_t age = firstActiveAge; age < sequence.ages.size(); ++age) {
    Value mask = arith::ConstantOp::create(
        builder, location, stateType,
        builder.getI64IntegerAttr(uint64_t{1} << age));
    Value presentBits = arith::AndIOp::create(builder, location, state, mask);
    Value active = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::ne, presentBits, zero);
    FailureOr<Value> matches = evaluateAge(sequence.ages[age]);
    if (failed(matches))
      return failure();
    Value fails = arith::AndIOp::create(
        builder, location, active,
        arith::XOrIOp::create(
            builder, location, *matches,
            arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                      builder.getBoolAttr(true))));
    if (failed(conditionalResult(fails, false,
                                 /*alreadyReported=*/false,
                                 /*vacuous=*/false, age)))
      return failure();
    Value advances = arith::AndIOp::create(builder, location, active, *matches);
    if (age + 1 == sequence.ages.size()) {
      if (failed(conditionalResult(advances, true,
                                   /*alreadyReported=*/false,
                                   sequence.vacuousSuccess, age)))
        return failure();
    } else {
      Value nextMask = arith::ConstantOp::create(
          builder, location, stateType,
          builder.getI64IntegerAttr(uint64_t{1} << (age + 1)));
      Value advancedBit =
          arith::SelectOp::create(builder, location, advances, nextMask, zero);
      nextState =
          arith::OrIOp::create(builder, location, nextState, advancedBit);
      routeCapturedAction(advances, age, age + 1);
    }
  }

  auto launchConsequent = [&](Value triggered) -> LogicalResult {
    if (nonoverlapped) {
      Value firstMask = arith::ConstantOp::create(builder, location, stateType,
                                                  builder.getI64IntegerAttr(1));
      Value started = arith::SelectOp::create(builder, location, triggered,
                                              firstMask, zero);
      nextState = arith::OrIOp::create(builder, location, nextState, started);
      // Action-control tasks do not affect an already executing attempt
      // (IEEE 1800-2023 20.11, LRM 42105–42127). Carry the permissions
      // through the clock separating the antecedent from the consequent.
      startCapturedAction(triggered, 0);
      return success();
    }

    FailureOr<Value> first = evaluateAge(sequence.ages.front());
    if (failed(first))
      return failure();
    Value matched = arith::AndIOp::create(builder, location, triggered, *first);
    Value failedStart = arith::AndIOp::create(
        builder, location, triggered,
        arith::XOrIOp::create(
            builder, location, *first,
            arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                      builder.getBoolAttr(true))));
    if (failed(conditionalResult(failedStart, false)))
      return failure();
    if (sequence.ages.size() == 1)
      return conditionalResult(matched, true,
                               /*alreadyReported=*/false,
                               sequence.vacuousSuccess);
    Value nextMask = arith::ConstantOp::create(builder, location, stateType,
                                               builder.getI64IntegerAttr(2));
    Value started =
        arith::SelectOp::create(builder, location, matched, nextMask, zero);
    nextState = arith::OrIOp::create(builder, location, nextState, started);
    startCapturedAction(matched, 1);
    return success();
  };

  if (implication && antecedentSequence.ages.size() > 1) {
    uint64_t antecedentBase = sequence.ages.size();
    for (uint64_t age = 1; age < antecedentSequence.ages.size(); ++age) {
      Value mask = arith::ConstantOp::create(
          builder, location, stateType,
          builder.getI64IntegerAttr(uint64_t{1} << (antecedentBase + age)));
      Value presentBits = arith::AndIOp::create(builder, location, state, mask);
      Value active = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ne, presentBits, zero);
      FailureOr<Value> matches = evaluateAge(antecedentSequence.ages[age]);
      if (failed(matches))
        return failure();
      Value advances =
          arith::AndIOp::create(builder, location, active, *matches);
      sim::mark<sim::metadata::ImplicationAntecedent>(advances.getDefiningOp());
      Value notMatches = arith::XOrIOp::create(
          builder, location, *matches,
          arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                    builder.getBoolAttr(true)));
      Value vacuous =
          arith::AndIOp::create(builder, location, active, notMatches);
      sim::mark<sim::metadata::ImplicationAntecedentFailure>(
          vacuous.getDefiningOp());
      if (shouldScheduleResult(!followedBy) &&
          failed(conditionalResult(vacuous, !followedBy,
                                   /*alreadyReported=*/false,
                                   /*vacuous=*/true)))
        return failure();
      if (age + 1 == antecedentSequence.ages.size()) {
        if (failed(launchConsequent(advances)))
          return failure();
      } else {
        Value nextMask = arith::ConstantOp::create(
            builder, location, stateType,
            builder.getI64IntegerAttr(uint64_t{1}
                                      << (antecedentBase + age + 1)));
        Value advancedBit = arith::SelectOp::create(builder, location, advances,
                                                    nextMask, zero);
        nextState =
            arith::OrIOp::create(builder, location, nextState, advancedBit);
      }
    }
  }

  FailureOr<Value> starts = implication
                                ? evaluateAge(antecedentSequence.ages.front())
                                : evaluateAge(sequence.ages.front());
  if (failed(starts))
    return failure();
  Value activeStart = gateNewAttempt(*starts, attemptEnabled);

  if (implication) {
    Value vacuous = arith::XOrIOp::create(
        builder, location, *starts,
        arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                  builder.getBoolAttr(true)));
    vacuous = gateNewAttempt(vacuous, attemptEnabled);
    // Implication succeeds vacuously when its antecedent is false. Followed-by
    // instead fails vacuously; temporal negation turns that result into a
    // vacuous success whose cover pass action must still execute.
    if (shouldScheduleResult(!followedBy) &&
        failed(conditionalResult(vacuous, !followedBy,
                                 /*alreadyReported=*/false,
                                 /*vacuous=*/true)))
      return failure();
    if (antecedentSequence.ages.size() == 1) {
      if (failed(launchConsequent(activeStart)))
        return failure();
    } else {
      uint64_t firstAntecedentAge = sequence.ages.size() + 1;
      Value firstMask = arith::ConstantOp::create(
          builder, location, stateType,
          builder.getI64IntegerAttr(uint64_t{1} << firstAntecedentAge));
      Value started = arith::SelectOp::create(builder, location, activeStart,
                                              firstMask, zero);
      nextState = arith::OrIOp::create(builder, location, nextState, started);
    }
  } else {
    // The age-zero attempt is evaluated directly every clock. Older attempts
    // are represented by the state bits handled above.
    Value failedStart = arith::XOrIOp::create(
        builder, location, *starts,
        arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                  builder.getBoolAttr(true)));
    failedStart = gateNewAttempt(failedStart, attemptEnabled);
    if (failed(conditionalResult(failedStart, false)))
      return failure();
    if (sequence.ages.size() == 1) {
      if (failed(conditionalResult(activeStart, true,
                                   /*alreadyReported=*/false,
                                   sequence.vacuousSuccess)))
        return failure();
    } else {
      Value nextMask = arith::ConstantOp::create(builder, location, stateType,
                                                 builder.getI64IntegerAttr(2));
      Value started = arith::SelectOp::create(builder, location, activeStart,
                                              nextMask, zero);
      nextState = arith::OrIOp::create(builder, location, nextState, started);
      startCapturedAction(activeStart, 1);
    }
  }

  if (stateStorage)
    sim::SimRefStoreOp::create(builder, location, nextState, stateStorage);
  for (auto [storage, nextCaptured] :
       llvm::zip_equal(attemptActionStateStorages, nextCapturedActionStates)) {
    auto stored =
        sim::SimRefStoreOp::create(builder, location, nextCaptured, storage);
    sim::mark<sim::metadata::ConcurrentAttemptActionStateStore>(stored);
  }
  cf::BranchOp::create(builder, location, wait);
  return success();
}

LogicalResult UnitLowering::lowerConcurrentAssertionImpl(
    semantic::SVConcurrentAssertionStatementOp op, bool useAutomaton) {
  return ConcurrentAssertionLowering(*this, op, useAutomaton).run();
}

} // namespace talos::simlowering
