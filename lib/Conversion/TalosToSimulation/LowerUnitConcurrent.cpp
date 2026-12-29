//===- LowerUnitConcurrent.cpp - AOT concurrent assertion monitors -------===//
//
// Compiles the bounded single-clock SVA slice and selected common persistent
// forms into ordinary simulation SSA. Runtime state is a compact bitset or an
// aggregate token DFA carried across clock suspensions; the runtime has no
// temporal interpreter and no solver dependency.
//
// This file holds the entry points, the compilation of properties into the
// sequence shapes of ConcurrentAssertionLowering.h, and these members of
// ConcurrentAssertionLowering: run(), the phases that classify the statement,
// prepare attempt control and analyze the property, the monitor of global
// future calls, and helpers all monitors use (match calls, coverage hits, weak
// completion). The other monitors live in the other LowerUnitConcurrent*.cpp
// files.
//
//===----------------------------------------------------------------------===//

#include "ConcurrentAssertionLowering.h"
#include "LowerUnit.h"
#include "PropertyAutomaton.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"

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

Value createPreponedSnapshotEvent(OpBuilder &builder, Location location,
                                  Value context) {
  return sim::SimContextEventOp::create(
      builder, location, sim::EventType::get(builder.getContext()), context,
      builder.getI64IntegerAttr(TALOS_RT_STABLE_HANDLE_PREPONED_EVENT));
}

void appendObserverRequest(sim::SimFuncOp function, schedule::Field name,
                           FlatSymbolRefAttr evaluator) {
  SmallVector<Attribute, 2> requests;
  if (auto existing = schedule::get<ArrayAttr>(function, name))
    llvm::append_range(requests, existing);
  if (!llvm::is_contained(requests, evaluator))
    requests.push_back(evaluator);
  schedule::set(function, name,
                ArrayAttr::get(function.getContext(), requests));
}

namespace {

static Operation *unwrapAssertionInstance(Operation *operation);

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

struct BooleanMinimizationStats {
  size_t alternativesBefore = 0;
  size_t alternativesAfter = 0;
  size_t literalsBefore = 0;
  size_t literalsAfter = 0;
  uint64_t solverQueries = 0;
  StringRef backend;
};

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
      Operation *flowing =
          getSequenceEndClock(children.front(), inheritedClock);
      FailureOr<MultiClockSequence> consequent =
          compileMultiClockSequence(children.back(), flowing);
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
          FailureOr<MultiClockSequence> branch =
              compileMultiClockSequence(operand, flowing);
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
/// The generated monitor (lowerPersistentRepetition) keeps aggregate token
/// counts per DFA state, so runtime memory is bounded by N rather than by the
/// number or age of live attempts. Locals, match items, branching terms, and
/// longer continuations require per-token data/correlation and remain
/// deliberately outside this compact representation.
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
/// traces. The branching monitors share sampled predicate values and keep one
/// compact attempt-age word per trace. This deliberately caps expansion: it is
/// a compile-time representation for small static SVA ranges, not a general
/// temporal interpreter.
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

/// Whether an attempt of the sequence `operation` can still be pending after
/// its first clock tick.
static bool sequenceSpansTicks(Operation *operation) {
  operation = unwrapAssertionInstance(operation);
  if (!operation)
    return true;
  SmallVector<Operation *> children = getChildren(operation);
  if (auto simple = dyn_cast<semantic::SVSimpleAssertionExprOp>(operation)) {
    bool repeats = simple.getHasRepetition() &&
                   (simple.getRepetitionKind() !=
                        semantic::SVSequenceRepetitionKind::Consecutive ||
                    simple.getRepetitionIsUnbounded() ||
                    simple.getRepetitionMax().value_or(
                        simple.getRepetitionMin().value_or(0)) > 1);
    return repeats ||
           (children.size() == 1 &&
            isa<semantic::SVAssertionInstanceExpressionOp>(children.front()) &&
            sequenceSpansTicks(children.front()));
  }
  if (auto concat = dyn_cast<semantic::SVSequenceConcatExprOp>(operation))
    return llvm::any_of(
               concat.getDelays(),
               [](Attribute attribute) {
                 auto delay = cast<DictionaryAttr>(attribute);
                 return delay.getAs<BoolAttr>("is_unbounded").getValue() ||
                        delay.getAs<IntegerAttr>("max").getInt() != 0;
               }) ||
           llvm::any_of(children, sequenceSpansTicks);
  if (isa<semantic::SVBinaryAssertionExprOp>(operation))
    return llvm::any_of(children, sequenceSpansTicks);
  if (isa<semantic::SVFirstMatchAssertionExprOp,
          semantic::SVSequenceWithMatchExprOp>(operation))
    return sequenceSpansTicks(children.front());
  return true;
}

/// The results that a pending attempt of a property can have when the run ends,
/// which depend on the part of the property that waits for another clock tick:
/// a weak part holds and a strong one does not (IEEE 1800-2023 16.12.2,
/// 16.12.10, 16.12.11, 16.12.13).
struct EndStrengths {
  bool weak = false;
  bool strong = false;
};

static void collectEndStrengths(Operation *operation, bool negated,
                                bool sequencesAreStrong,
                                EndStrengths &strengths) {
  auto note = [&](bool strong) {
    (strong != negated ? strengths.strong : strengths.weak) = true;
  };
  auto visit = [&](Operation *operand, bool negates = false) {
    collectEndStrengths(operand, negated != negates, sequencesAreStrong,
                        strengths);
  };
  operation = unwrapAssertionInstance(operation);
  if (!operation)
    return note(true), note(false);
  SmallVector<Operation *> children = getChildren(operation);
  if (auto strength =
          dyn_cast<semantic::SVStrongWeakAssertionExprOp>(operation)) {
    if (sequenceSpansTicks(children.front()))
      note(strength.getStrength() == semantic::SVAssertionStrength::Strong);
    return;
  }
  if (auto unary = dyn_cast<semantic::SVUnaryAssertionExprOp>(operation)) {
    using Operator = semantic::SVAssertionUnaryOperator;
    Operator kind = unary.getOperatorKind();
    if (kind == Operator::Not)
      return visit(children.front(), /*negates=*/true);
    if (!unary.getHasRange() || unary.getRangeIsUnbounded() ||
        unary.getRangeMax().value_or(unary.getRangeMin().value_or(0)) != 0)
      note(kind == Operator::SNextTime || kind == Operator::SAlways ||
           kind == Operator::SEventually);
    return visit(children.front());
  }
  if (isa<semantic::SVConditionalAssertionExprOp>(operation)) {
    for (Operation *branch : ArrayRef<Operation *>(children).drop_front())
      visit(branch);
    return;
  }
  if (isa<semantic::SVAbortAssertionExprOp,
          semantic::SVDisableIffAssertionExprOp,
          semantic::SVClockingAssertionExprOp>(operation))
    return visit(children.back());
  if (auto choice = dyn_cast<semantic::SVCaseAssertionExprOp>(operation)) {
    size_t index = 1;
    for (Attribute labels : choice.getItemGroupSizes()) {
      index += cast<IntegerAttr>(labels).getInt();
      visit(children[index++]);
    }
    if (choice.getHasDefault())
      visit(children[index]);
    return;
  }
  if (auto binary = dyn_cast<semantic::SVBinaryAssertionExprOp>(operation)) {
    using Operator = semantic::SVAssertionBinaryOperator;
    switch (binary.getOperatorKind()) {
    case Operator::And:
    case Operator::Or:
      visit(children.front());
      return visit(children.back());
    case Operator::Iff:
      for (Operation *child : children)
        visit(child), visit(child, /*negates=*/true);
      return;
    case Operator::Implies:
      visit(children.front(), /*negates=*/true);
      return visit(children.back());
    case Operator::Until:
    case Operator::UntilWith:
    case Operator::SUntil:
    case Operator::SUntilWith:
      note(binary.getOperatorKind() == Operator::SUntil ||
           binary.getOperatorKind() == Operator::SUntilWith);
      visit(children.front());
      return visit(children.back());
    case Operator::OverlappedImplication:
    case Operator::NonOverlappedImplication:
    case Operator::OverlappedFollowedBy:
    case Operator::NonOverlappedFollowedBy: {
      bool nonoverlapped =
          binary.getOperatorKind() == Operator::NonOverlappedImplication ||
          binary.getOperatorKind() == Operator::NonOverlappedFollowedBy;
      if (nonoverlapped || sequenceSpansTicks(children.front()))
        note(binary.getOperatorKind() == Operator::OverlappedFollowedBy ||
             binary.getOperatorKind() == Operator::NonOverlappedFollowedBy);
      return visit(children.back());
    }
    case Operator::Intersect:
    case Operator::Throughout:
    case Operator::Within:
      break;
    }
  }
  if (sequenceSpansTicks(operation))
    note(sequencesAreStrong);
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
  if (!clock || getChildren(clock).size() != (clock.getHasIff() ? 2u : 1u))
    return emitError(getSemanticLocation(resolvedClock))
               << "sequence endpoint monitor requires one event expression "
                  "with an optional iff condition as its clock",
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
  beginSampledTick(sample);

  bool savedSampleAssertionValues = sampleAssertionValues;
  sampleAssertionValues = true;
  Operation *savedSampledClock = activeSampledClock;
  activeSampledClock = clock;
  llvm::scope_exit restoreSampling([&] {
    sampleAssertionValues = savedSampleAssertionValues;
    activeSampledClock = savedSampledClock;
    sampledTick.reset();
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
  // so its cost and behavior do not change. One it rejects, with nothing of it
  // kept, runs through the automaton. If that rejects it too, the monitor's
  // diagnostics stand, unless only its size keeps the automaton from it. The
  // automaton comes first for an operand that no word matches, and under
  // assertion action control where the vacuity at the end of the run depends on
  // the operator.
  SmallVector<Operation *> children = getChildren(op);
  size_t propertyIndex =
      static_cast<size_t>(op.getHasDefaultDisable()) +
      static_cast<size_t>(op.getHasContextualClock().value_or(false)) +
      static_cast<size_t>(static_cast<bool>(op.getDefaultClockingSymbolAttr()));
  bool actionControlled =
      sim::has<sim::metadata::AssertionActionControlled>(op);
  if (propertyIndex >= children.size() ||
      op.getIsProcedural().value_or(false) ||
      op.getAssertionKind() == semantic::SVAssertionKind::Expect ||
      op.getAssertionKind() == semantic::SVAssertionKind::CoverSequence)
    return lowerConcurrentAssertionImpl(op, /*useAutomaton=*/false);
  bool automatonFirst =
      actionControlled &&
      children[propertyIndex]
          ->walk([](semantic::SVUnaryAssertionExprOp unary) {
            return unary.getOperatorKind() ==
                           semantic::SVAssertionUnaryOperator::Not
                       ? WalkResult::advance()
                       : WalkResult::interrupt();
          })
          .wasInterrupted();
  if (!automatonFirst) {
    CapturedDiagnostics captured(op.getContext());
    automatonFirst = hasImpossibleSequence(children[propertyIndex]);
  }

  Block *startBlock = builder.getInsertionBlock();
  Operation *lastInBlock = startBlock->empty() ? nullptr : &startBlock->back();
  Block *lastBlock = &function.getBody().back();
  Operation *lastBefore = outlines.before && !outlines.before->empty()
                              ? &outlines.before->back()
                              : nullptr;
  Operation *firstAfter = outlines.after && !outlines.after->empty()
                              ? &outlines.after->front()
                              : nullptr;
  DictionaryAttr attributes = function->getAttrDictionary();
  SmallVector<std::pair<Location, std::string>> boundedErrors, sizeErrors;
  bool tooLarge = false;
  {
    CapturedDiagnostics captured(op.getContext());
    if (succeeded(lowerConcurrentAssertionImpl(op, automatonFirst, &tooLarge)))
      return success();
    if (tooLarge)
      sizeErrors = std::move(captured.errors);
    else if (!automatonFirst)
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
  while (outlines.before && !outlines.before->empty() &&
         &outlines.before->back() != lastBefore)
    outlines.before->back().erase();
  while (outlines.after && !outlines.after->empty() &&
         &outlines.after->front() != firstAfter)
    outlines.after->front().erase();
  function->setAttrs(attributes);
  setCurrent(startBlock);

  {
    CapturedDiagnostics captured(op.getContext());
    bool secondTooLarge = false;
    if (succeeded(
            lowerConcurrentAssertionImpl(op, !automatonFirst, &secondTooLarge)))
      return success();
    if (secondTooLarge)
      sizeErrors = std::move(captured.errors);
    else if (automatonFirst)
      boundedErrors = std::move(captured.errors);
  }
  for (const auto &[at, message] :
       sizeErrors.empty() ? boundedErrors : sizeErrors)
    emitError(at) << message;
  return failure();
}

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

LogicalResult ConcurrentAssertionLowering::classifyStatement() {
  {
    size_t propertyIndex =
        static_cast<size_t>(op.getHasDefaultDisable()) +
        static_cast<size_t>(op.getHasContextualClock().value_or(false)) +
        static_cast<size_t>(
            static_cast<bool>(op.getDefaultClockingSymbolAttr()));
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
      SmallVector<std::pair<Location, std::string>> errors;
      auto compile = [&](PropertyVacuity vacuity) {
        CapturedDiagnostics captured(op.getContext());
        automatonTooLarge = false;
        FailureOr<PropertyAutomaton> compiled = compilePropertyAutomaton(
            children[propertyIndex],
            op.getAssertionKind() != semantic::SVAssertionKind::Assert &&
                op.getAssertionKind() != semantic::SVAssertionKind::Assume,
            vacuity,
            [&](Operation *nestedClock) {
              return nestedClock == assertionClock ||
                     areEquivalentDirectClocks(nestedClock, assertionClock);
            },
            automatonTooLarge);
        if (failed(compiled) && errors.empty())
          errors = std::move(captured.errors);
        return compiled;
      };
      auto compileWithoutVacuity = [&] {
        FailureOr<PropertyAutomaton> compiled =
            compile(PropertyVacuity::Ignore);
        if (failed(compiled) && automatonTooLarge)
          compiled = compile(PropertyVacuity::KeepOperators);
        return compiled;
      };
      // Only the pass action tells a vacuous pass from another one, where a
      // control can turn it off for vacuous passes alone.
      bool observesVacuity =
          op.getHasPassAction() &&
          !isa<semantic::SVEmptyStatementOp>(children[propertyIndex + 1]) &&
          sim::has<sim::metadata::AssertionVacuityControlled>(op);
      FailureOr<PropertyAutomaton> compiled =
          observesVacuity ? compile(PropertyVacuity::Classify)
                          : compileWithoutVacuity();
      if (failed(compiled)) {
        if (observesVacuity && automatonTooLarge) {
          bool isVacuityTooLarge = succeeded(compileWithoutVacuity());
          automatonTooLarge = true;
          if (isVacuityTooLarge)
            return emitError(errors.front().first)
                       << "this property is too large to execute with its "
                          "vacuous passes told apart, which it needs as it has "
                          "a pass action and $assertvacuousoff, "
                          "$assertnonvacuouson or $assertcontrol selects it",
                   failure();
        }
        for (const auto &[at, message] : errors)
          emitError(at) << message;
        return failure();
      }
      automaton = std::move(*compiled);

      MLIRContext *semanticContext = op.getContext();
      OpBuilder stubBuilder(semanticContext);
      Attribute node = root->getAttr("node_id");
      Type bit =
          semantic::IntegralType::get(semanticContext, 1, false, false, 0, 0,
                                      semantic::SVIntegralFlavor::Bit);
      OperationState literal(root->getLoc(),
                             semantic::SVIntegerLiteralOp::getOperationName());
      literal.addAttribute("node_id", node);
      literal.addAttribute("semantic_type", TypeAttr::get(bit));
      literal.addAttribute("is_signed", stubBuilder.getBoolAttr(false));
      literal.addAttribute("constant_value", stubBuilder.getStringAttr("1'b1"));
      literal.addRegion()->push_back(new Block());
      OperationState simple(
          root->getLoc(),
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
      root->getBlock()->getOperations().insert(root->getIterator(),
                                               automatonStub);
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
    // The procedure reaches the assertion once, at time zero, so it makes one
    // attempt, at the first tick of its leading clock (16.14.6, 16.12.11).
    proceduralStatement = false;
    soleAttemptPending = sim::SimRefAllocOp::create(
        builder, location,
        sim::RefType::get(function.getContext(), builder.getI1Type()),
        arith::ConstantIntOp::create(builder, location, 1, 1));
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
  return success();
}

LogicalResult ConcurrentAssertionLowering::prepareAttemptControl() {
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
    disable = children[leadingChildCount++];
  }
  Operation *contextualClock = nullptr;
  if (op.getHasContextualClock().value_or(false)) {
    if (leadingChildCount >= children.size() ||
        !isa<semantic::SVSignalEventControlOp, semantic::SVEventListControlOp>(
            children[leadingChildCount]))
      return op.emitError("missing resolved contextual clock event"), failure();
    contextualClock = children[leadingChildCount++];
  }
  Operation *defaultClock = nullptr;
  if (op.getDefaultClockingSymbolAttr()) {
    if (leadingChildCount >= children.size() ||
        !isa<semantic::SVSignalEventControlOp, semantic::SVEventListControlOp>(
            children[leadingChildCount]))
      return op.emitError("missing resolved default clock event"), failure();
    defaultClock = children[leadingChildCount++];
  }
  size_t expected = leadingChildCount + 1 +
                    static_cast<size_t>(op.getHasPassAction()) +
                    static_cast<size_t>(op.getHasFailAction());
  if (children.size() != expected)
    return op.emitError("malformed concurrent assertion inventory"), failure();

  children[leadingChildCount]->walk<WalkOrder::PreOrder>(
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
  children[leadingChildCount]->walk(
      [&](semantic::SVSequenceWithMatchExprOp) { matchItems = true; });
  localMonitor = localInstance || (matchItems && !expectMonitor);

  property = unwrapAssertionInstance(children[leadingChildCount]);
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
  // a list of events needs no further handling by the monitor.
  if (auto list = dyn_cast<semantic::SVEventListControlOp>(clock)) {
    clockEventList = llvm::all_of(getChildren(list), [](Operation *member) {
      auto event = dyn_cast<semantic::SVSignalEventControlOp>(member);
      if (!event)
        return false;
      SmallVector<Operation *> eventChildren = getChildren(event);
      return eventChildren.size() == (event.getHasIff() ? 2u : 1u);
    });
  }
  if (!clockEventList &&
      (!clockEvent || clockChildren.size() != expectedClockChildren))
    return emitError(getSemanticLocation(clock))
               << "a concurrent assertion requires a clock that is an event "
                  "expression with an optional iff condition or a list of them",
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
  return success();
}

LogicalResult ConcurrentAssertionLowering::lowerGlobalFutureCalls() {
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
      [&](ArrayRef<std::pair<Operation *, Value>> operandCaptures,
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
    sim::set<sim::metadata::CalleeCaptures>(op,
                                            builder.getArrayAttr(capturePaths));
    sim::set<sim::metadata::ForkCodeUnitId>(
        op, builder.getI64IntegerAttr(stableCodeUnitID(identity)));
    sim::mark<sim::metadata::GlobalFutureResolver>(op);
    FailureOr<std::pair<sim::SimFuncOp, SmallVector<Value>>> resolver =
        unit.outlineForkBranch(op, node, vacuous ? 33 : 32,
                               monitorHomeRegion,
                               /*captureReferences=*/true, operandCaptures,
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
    dropCarriedVPILocals(resolver->first);
    sim::mark<sim::metadata::GlobalFutureResolver>(resolver->first);
    ::talos::schedule::set<::talos::schedule::Field::DetachedControls>(
        resolver->first, builder.getUnitAttr());
    ::talos::schedule::set<::talos::schedule::Field::PrimeOnSpawn>(
        resolver->first, builder.getUnitAttr());
    sim::SimSpawnOp::create(builder, location, resolver->first.getSymNameAttr(),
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
          builder, location, builder.getI64Type(), context, assertionControlID);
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
          disable, binding, *initial, "future_cancel", sim::EventRegion::Active,
          {pending}, [&](OpBuilder &actor, Block &entry) {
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
  unit.beginSampledTick(sample);
  Value attemptEnabled = queryAttemptEnabledForCoverage();
  emitEvaluationCoverageHit(attemptEnabled);

  Value handoff;
  if (pending) {
    handoff = sim::SimRefLoadOp::create(builder, location, builder.getI1Type(),
                                        pending);
    sim::SimRefStoreOp::create(
        builder, location,
        arith::ConstantIntOp::create(builder, location, 0, 1), pending);
    if (killEpoch) {
      Value context = function.getBody().front().getArgument(0);
      auto epoch = sim::SimAssertionKillEpochOp::create(
          builder, location, builder.getI64Type(), context, assertionControlID);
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
      cf::CondBranchOp::create(builder, location, attemptEnabled, enabledSpawn,
                               ValueRange{}, wait, ValueRange{});
      unit.setCurrent(enabledSpawn);
    }
  }

  SmallVector<std::pair<Operation *, Value>> operandCaptures;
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
        operandCaptures.emplace_back(node, *value);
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
      FailureOr<Value> currentValue =
          unit.lowerSampledValue(arguments.front(), getSemanticLocation(call));
      if (failed(currentValue))
        return failure();
      futureCurrentCaptures.emplace_back(call.getOperation(), *currentValue);
    }
  }

  if (failed(spawnResolver(operandCaptures, futureCurrentCaptures)))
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
      llvm::SaveAndRestore<Operation *> sampledClock(activeSampledClock, clock);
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
      if (failed(spawnResolver({}, {}, {{globalFutureVacuousCapture, marker}})))
        return failure();
    }
    cf::BranchOp::create(builder, location, wait);
  }
  sim::mark<sim::metadata::GlobalFutureMonitor>(function);
  return success();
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
  auto design = unit.designOp;
  if (!design)
    return function.emitError(
        "ordered assertion match calls require a simulation design");
  auto [scopeID, parentHierarchy] = unit.getCodeUnit();
  std::string hierarchy =
      (Twine(parentHierarchy) + ".$concurrent_match_chain." + Twine(occurrence))
          .str();

  OpBuilder outlineBuilder = unit.getOutlineBuilder();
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
        FailureOr<Type> type = queryNormalizedSemanticType(nested);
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
                             sim::EventRegion::Reactive,
                             /*captureReferences=*/false, sampledArguments);
  if (previousCodeUnit)
    sim::set<sim::metadata::ForkCodeUnitId>(item, previousCodeUnit);
  else
    sim::remove<sim::metadata::ForkCodeUnitId>(item);
  if (failed(callback))
    return failure();
  sim::mark<sim::metadata::ConcurrentMatchCall>(callback->first);
  ::talos::schedule::set<::talos::schedule::Field::DetachedControls>(
      callback->first, builder.getUnitAttr());
  return OutlinedMatchCall{callback->first, std::move(callback->second),
                           getSemanticLocation(item)};
}

LogicalResult ConcurrentAssertionLowering::analyzeProperty() {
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
          Operation *consequentSequence =
              unwrapAssertionInstance(firstChildren.front());
          if (consequentSequence) {
            directFirstMatchConsequent = executableRhs;
            directFirstMatchConsequentSequence = consequentSequence;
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
      // Every match of the outer antecedent evaluates the inner property on
      // its own (IEEE 1800-2023 16.12.7), so a first_match in the inner
      // antecedent selects among the matches that start from that one only.
      for (auto [prefixIndex, prefix] : llvm::enumerate(*lhs))
        for (const FixedSequence &suffix : *inner) {
          FixedSequence qualifiedSuffix = suffix;
          qualifyFirstMatchGroups(qualifiedSuffix, operand, prefixIndex);
          FixedSequence combined = prefix;
          fusible &=
              succeeded(appendFixedSequence(combined, qualifiedSuffix, delay));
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
      // The aggregate DFA keeps an attempt through the matches of a goto or
      // nonconsecutive repetition that ends the antecedent. In every other form
      // one attempt can hold several tokens, and only its last match decides it
      // (IEEE 1800-2023 16.12.7).
      if (repetitionLhs->hasTerminal ||
          repetitionLhs->kind ==
              semantic::SVSequenceRepetitionKind::Consecutive)
        return emitError(getSemanticLocation(operands.front()))
                   << "persistent implication antecedents currently require a "
                      "goto or nonconsecutive repetition at their end",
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
  if (!implication && !expectMonitor && !endStrength && !multiClockAttempt &&
      !hasPersistentDelay && !hasPersistentUnary && !hasPersistentUntil &&
      !hasPersistentRepetition) {
    EndStrengths strengths;
    collectEndStrengths(property, /*negated=*/false,
                        /*sequencesAreStrong=*/!assertion, strengths);
    if (strengths.weak && strengths.strong)
      return emitError(getSemanticLocation(property))
                 << "a property whose pending attempts end with weak and "
                    "strong "
                    "operators requires per-progress end-of-simulation "
                    "completion metadata",
             failure();
    if (strengths.weak || strengths.strong) {
      if (!endStrengthSource)
        endStrengthSource = property;
      plainEndStrong = strengths.strong;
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
  return success();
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
  // plain true property at its root, whose clock, disable, assertion control
  // and reports are those of the real one. See the loop lowerAutomaton emits.
  auto restoreAutomatonProperty = llvm::scope_exit([&] {
    if (!automatonProperty)
      return;
    automatonProperty->moveBefore(automatonStub);
    automatonStub->erase();
  });

  if (failed(classifyStatement()))
    return failure();
  if (proceduralStatement && !proceduralAttempt)
    return lowerProceduralStatement();

  expect = op.getAssertionKind() == semantic::SVAssertionKind::Expect;
  expectMonitor = sim::has<sim::metadata::ExpectMonitor>(op);

  if (expect && !expectMonitor)
    return lowerExpect();
  if (failed(prepareAttemptControl()))
    return failure();
  if (!globalFutureCalls.empty())
    return lowerGlobalFutureCalls();
  if (failed(analyzeProperty()))
    return failure();
  if (expectMonitor)
    return lowerExpectMonitor();
  if (failed(prepareMonitorState()))
    return failure();
  if (proceduralAttempt)
    return lowerProceduralAttempt();
  if (windowSequence)
    return lowerWindowSequence();
  if (automaton)
    return lowerAutomaton();
  if (failed(prepareStrengthAndAbort()))
    return failure();
  if (hasPersistentDelay)
    return lowerPersistentDelay();
  if (hasPersistentUnary)
    return lowerPersistentUnary();
  if (hasPersistentUntil)
    return lowerPersistentUntil();
  if (hasPersistentRepetition)
    return lowerPersistentRepetition();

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

  if (multiClockAttempt)
    return lowerMultiClock();
  if (branchingAntecedent)
    return lowerBranchingAntecedent();
  if (branchingSequence || branchingConsequent)
    return lowerBranchingSequence();
  if (localMonitor)
    return lowerLocalMonitor();
  return lowerSingleClockMonitor();
}

LogicalResult UnitLowering::lowerConcurrentAssertionImpl(
    semantic::SVConcurrentAssertionStatementOp op, bool useAutomaton,
    bool *automatonTooLarge) {
  ConcurrentAssertionLowering lowering(*this, op, useAutomaton);
  llvm::scope_exit leaveTick([&] { sampledTick.reset(); });
  LogicalResult lowered = lowering.run();
  if (automatonTooLarge)
    *automatonTooLarge = lowering.isAutomatonTooLarge();
  return lowered;
}

} // namespace talos::simlowering
