//===- PropertyAutomaton.cpp - Deterministic automaton of an SVA property -===//
//
// IEEE 1800-2023 F.5 defines satisfaction over words. This takes the derivative
// of a property by one letter, the valuation of its Boolean atoms at a clock
// tick: a sequence through its regular-expression derivative, and a property
// through the operator's rule. Interning the results makes the states finite, and
// a recursive instance (16.12.17) is one more interned state.
//
//===----------------------------------------------------------------------===//

#include "PropertyAutomaton.h"

#include "Detail.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"

#include <algorithm>
#include <map>
#include <tuple>
#include <vector>

using namespace mlir;

namespace talos::simlowering {
namespace {

using semantic::SVAssertionBinaryOperator;
using semantic::SVAssertionUnaryOperator;

constexpr unsigned kMaxAtomsPerState = 16;
/// The monitor pays for each state, so the limit counts those that are left
/// when equal ones are merged. The construction finds many more, above all when
/// a four-state operand and its negation are different Booleans.
constexpr unsigned kMaxStates = 256;
constexpr unsigned kMaxBuiltStates = 1u << 15;
constexpr unsigned kMaxNodes = 1u << 18;
constexpr int64_t kMaxExpansion = 1024;
/// The steps that the construction may take, about half a second altogether.
constexpr unsigned kMaxWork = 1u << 25;
/// The decisions that merging equal states may visit.
constexpr size_t kMaxMergeWork = 1u << 24;
/// The derivatives that all searches for a match in one property may compute.
constexpr unsigned kMaxMatchSearch = 1u << 14;

/// Letters are valuations of atoms, as one bit per atom index.
using Valuation = std::vector<bool>;

//===----------------------------------------------------------------------===//
// Sequences
//===----------------------------------------------------------------------===//

enum class RK {
  Fail,
  Empty,
  Any,
  Atom,
  NotAtom,
  Cat,
  Fuse,
  Or,
  Star,
  Inter,
  First,
  Through
};

struct Regex {
  RK kind;
  int a = -1;
  int b = -1;
  bool operator<(const Regex &o) const {
    return std::tie(kind, a, b) < std::tie(o.kind, o.a, o.b);
  }
};

//===----------------------------------------------------------------------===//
// Properties
//===----------------------------------------------------------------------===//

enum class FK {
  // The outcome of an attempt. A property that fails vacuously (16.14.8) fails
  // as any other, but it leaves the enclosing or and not vacuous.
  PassVacuous,
  Pass,
  Fail,
  FailVacuous,
  // a: sequence. b: 1 when strong.
  Sequence,
  // a: antecedent sequence still running. b: formula a match starts.
  Trigger,
  And,
  Or,
  // a: left. b: right. Only where vacuity counts.
  Implies,
  // a, b: operands. Only where vacuity counts.
  Iff,
  Not,
  // a: formula with its result, but always vacuous. Only where vacuity counts.
  Vacuous,
  // a: formula after this letter. b: 1 when strong.
  Next,
  // a: formula starting at the next letter. b: 1 when that letter has to exist.
  Await,
  // a: formula holding at every letter.
  Always,
  // a: formula that some letter satisfies.
  SEventually,
  // a: left. b: right. c bit 0: strong, bit 1: until_with.
  Until,
  // a: atom. b: then. c: else.
  If,
  // a: atom. b: operand. c bit 0: accept_on, bit 1: asynchronous.
  Abort,
  // a: index of the call body.
  Call,
  // The operands of an always, eventually or until at the ticks so far, in
  // their order. operands: a Link and a formula by turns. a: the operator from
  // the next tick on. Only where vacuity counts.
  Chain,
};

/// How an operand in a Chain combines with what comes after it. What comes
/// after an And counts for vacuity only when the operand holds, and what comes
/// after an Or only when it does not (16.14.8 p to y). A Count is there for its
/// vacuity.
enum Link { LinkAnd, LinkOr, LinkCount };

struct Formula {
  FK kind;
  int a = -1;
  int b = -1;
  int c = -1;
  std::vector<int> operands = {};
  bool operator<(const Formula &o) const {
    return std::tie(kind, a, b, c, operands) <
           std::tie(o.kind, o.a, o.b, o.c, o.operands);
  }
};

class Compiler {
public:
  Compiler(bool strongSequences, PropertyVacuity vacuity,
           llvm::function_ref<bool(Operation *)> sameClock)
      : strongSequences(strongSequences),
        classifyVacuity(vacuity != PropertyVacuity::Ignore),
        reportVacuity(vacuity == PropertyVacuity::Classify),
        sameClock(sameClock) {
    failRegex = internRegex({RK::Fail});
    emptyRegex = internRegex({RK::Empty});
    anyRegex = internRegex({RK::Any});
    vacuous = intern({FK::PassVacuous});
    pass = intern({FK::Pass});
    fail = intern({FK::Fail});
    vacuousFail = classifyVacuity ? intern({FK::FailVacuous}) : fail;
  }

  FailureOr<PropertyAutomaton> compile(Operation *property);

  /// Whether compile() failed because the property is too large.
  bool isTooLarge() const { return tooLarge; }

  /// Whether no word matches `sequence`, whatever its Booleans are.
  bool isImpossible(Operation *sequence) {
    FailureOr<int> regex = buildSequence(sequence);
    return succeeded(regex) && work != 0 && !nullable(*regex) &&
           !matchable(*regex);
  }

private:
  bool strongSequences;
  /// Whether formulas tell vacuous results, and whether outcomes do.
  bool classifyVacuity, reportVacuity;
  llvm::function_ref<bool(Operation *)> sameClock;
  bool invalid = false, tooLarge = false;

  std::vector<Regex> regexes;
  std::map<Regex, int> regexIds;
  std::vector<bool> nullables;
  std::vector<Formula> formulas;
  std::map<Formula, int> formulaIds;
  SmallVector<Operation *> atoms;
  SmallVector<bool> negatedAtoms;
  llvm::DenseMap<std::pair<Operation *, unsigned>, int> atomIds;
  SmallVector<int> asyncAtoms;
  std::vector<int> callBodies;
  llvm::DenseMap<int, bool> matchableRegexes, intersections;
  // Per value of isDecided.
  llvm::DenseMap<int, bool> decidedFalse, decidedTrue;
  llvm::DenseMap<int, int> satisfiedDerivatives;
  unsigned matchSearch = kMaxMatchSearch;
  unsigned work = kMaxWork;
  /// Whether `steps` more are allowed. The results after that are meaningless.
  bool spend(size_t steps = 1) {
    work -= std::min<size_t>(work, steps);
    return work != 0;
  }
  struct ActiveInstance {
    StringRef path;
    SmallVector<Operation *> arguments;
    int call;
    bool recursive = false;
  };
  std::vector<ActiveInstance> activeInstances;

  int failRegex, emptyRegex, anyRegex;
  int vacuous, pass, fail, vacuousFail;

  LogicalResult reject(Operation *at, const Twine &message) {
    invalid = true;
    emitError(getSemanticLocation(at)) << message;
    return failure();
  }

  LogicalResult rejectSize(Operation *at, const Twine &message) {
    tooLarge = true;
    return reject(at, message);
  }

  int internRegex(Regex regex) {
    auto [found, inserted] = regexIds.try_emplace(regex, regexes.size());
    if (inserted) {
      regexes.push_back(regex);
      nullables.push_back(computeNullable(regex));
    }
    return found->second;
  }
  int intern(Formula formula) {
    auto [found, inserted] = formulaIds.try_emplace(formula, formulas.size());
    if (inserted)
      formulas.push_back(formula);
    return found->second;
  }
  int atomOf(Operation *expression, bool negated = false) {
    auto [found, inserted] = atomIds.try_emplace(
        std::make_pair(expression, unsigned(negated)), atoms.size());
    if (inserted) {
      atoms.push_back(expression);
      negatedAtoms.push_back(negated);
    }
    return found->second;
  }

  /// The atom of the negation of the one that `atom` stands for, or -1.
  int oppositeOf(int atom) const {
    auto found = atomIds.find(
        std::make_pair(atoms[atom], unsigned(!negatedAtoms[atom])));
    return found == atomIds.end() ? -1 : found->second;
  }

  // Regular expression constructors, with the algebra that keeps them finite.
  int rAtom(int atom) { return internRegex({RK::Atom, atom}); }
  /// The Boolean `!expression`. An X or Z makes neither the expression nor its
  /// negation true (11.4.7), so a four-state one is an atom of its own.
  int rNot(Operation *expression) {
    auto type = expression->getAttrOfType<TypeAttr>("semantic_type");
    if (type && isFourStateSemanticType(type.getValue()))
      return rAtom(atomOf(expression, /*negated=*/true));
    return internRegex({RK::NotAtom, atomOf(expression)});
  }
  int rCat(int x, int y) {
    if (!spend() || x == failRegex || y == failRegex)
      return failRegex;
    if (x == emptyRegex)
      return y;
    if (y == emptyRegex)
      return x;
    if (regexes[x].kind == RK::Cat)
      return rCat(regexes[x].a, rCat(regexes[x].b, y));
    return internRegex({RK::Cat, x, y});
  }
  // F.5.2: the operands of ##0 overlap on one letter, so neither can be empty.
  int rFuse(int x, int y) {
    if (x == failRegex || y == failRegex || x == emptyRegex || y == emptyRegex)
      return failRegex;
    return internRegex({RK::Fuse, x, y});
  }
  int rOr(int x, int y) {
    if (x == failRegex || x == y)
      return y;
    if (y == failRegex)
      return x;
    // Keep alternatives right-nested, sorted and unique.
    SmallVector<int> alternatives;
    auto flatten = [&](auto &&self, int regex) -> void {
      if (regexes[regex].kind == RK::Or) {
        self(self, regexes[regex].a);
        self(self, regexes[regex].b);
      } else {
        alternatives.push_back(regex);
      }
    };
    flatten(flatten, x);
    flatten(flatten, y);
    spend(alternatives.size());
    llvm::sort(alternatives);
    alternatives.erase(llvm::unique(alternatives), alternatives.end());
    int result = alternatives.back();
    for (size_t index = alternatives.size() - 1; index-- > 0;)
      result = internRegex({RK::Or, alternatives[index], result});
    return result;
  }
  int rStar(int x) {
    if (x == failRegex || x == emptyRegex)
      return emptyRegex;
    if (regexes[x].kind == RK::Star)
      return x;
    return internRegex({RK::Star, x});
  }
  int rInter(int x, int y) {
    if (x == failRegex || y == failRegex)
      return failRegex;
    if (x == y)
      return x;
    if (x == emptyRegex || y == emptyRegex)
      return nullable(x) && nullable(y) ? emptyRegex : failRegex;
    if (x > y)
      std::swap(x, y);
    return internRegex({RK::Inter, x, y});
  }
  int rFirst(int x) {
    if (x == failRegex || x == emptyRegex)
      return x;
    return internRegex({RK::First, x});
  }
  int rThrough(int atom, int x) {
    if (x == failRegex || x == emptyRegex)
      return x;
    return internRegex({RK::Through, atom, x});
  }
  /// x repeated between `minimum` and `maximum` times, or without a maximum.
  int rRepeat(int x, int64_t minimum, std::optional<int64_t> maximum) {
    int result = emptyRegex;
    int optional = emptyRegex;
    if (maximum) {
      for (int64_t index = *maximum; index > minimum; --index)
        optional = rOr(emptyRegex, rCat(x, optional));
      result = optional;
    } else {
      result = rStar(x);
    }
    for (int64_t index = 0; index != minimum; ++index)
      result = rCat(x, result);
    return result;
  }

  bool nullable(int regex) const { return nullables[regex]; }
  bool computeNullable(const Regex &r) const {
    switch (r.kind) {
    case RK::Fail:
    case RK::Any:
    case RK::Atom:
    case RK::NotAtom:
    case RK::Fuse:
      return false;
    case RK::Empty:
    case RK::Star:
      return true;
    case RK::Cat:
    case RK::Inter:
      return nullable(r.a) && nullable(r.b);
    case RK::Or:
      return nullable(r.a) || nullable(r.b);
    case RK::First:
      return nullable(r.a);
    case RK::Through:
      return nullable(r.b);
    }
    return false;
  }

  /// The derivative by the letter that satisfies every Boolean expression (T in
  /// F.5). Meaningless once the search limit is reached.
  int deriveSatisfied(int regex) {
    auto known = satisfiedDerivatives.find(regex);
    if (known != satisfiedDerivatives.end())
      return known->second;
    if (matchSearch == 0)
      return failRegex;
    --matchSearch;
    int derived = computeSatisfied(regexes[regex]);
    if (matchSearch != 0)
      satisfiedDerivatives[regex] = derived;
    return derived;
  }

  int computeSatisfied(Regex r) {
    switch (r.kind) {
    case RK::Fail:
    case RK::Empty:
      return failRegex;
    case RK::Any:
    case RK::Atom:
    case RK::NotAtom:
      return emptyRegex;
    case RK::Or:
      return rOr(deriveSatisfied(r.a), deriveSatisfied(r.b));
    case RK::Cat: {
      int left = rCat(deriveSatisfied(r.a), r.b);
      return nullable(r.a) ? rOr(left, deriveSatisfied(r.b)) : left;
    }
    case RK::Fuse: {
      int derived = deriveSatisfied(r.a);
      int left = rFuse(derived, r.b);
      return nullable(derived) ? rOr(left, deriveSatisfied(r.b)) : left;
    }
    case RK::Star:
      return rCat(deriveSatisfied(r.a), rStar(r.a));
    case RK::Inter:
      return rInter(deriveSatisfied(r.a), deriveSatisfied(r.b));
    case RK::First:
      // F.5.2 negates the earlier matches, which exchanges T with the letter
      // that satisfies nothing, so none of them exists.
      return deriveSatisfied(r.a);
    case RK::Through:
      return deriveSatisfied(r.b);
    }
    return failRegex;
  }

  bool hasIntersection(int regex) {
    auto known = intersections.find(regex);
    if (known != intersections.end())
      return known->second;
    Regex r = regexes[regex];
    bool result = false;
    switch (r.kind) {
    case RK::Inter:
      result = true;
      break;
    case RK::Cat:
    case RK::Fuse:
    case RK::Or:
      result = hasIntersection(r.a) || hasIntersection(r.b);
      break;
    case RK::Star:
    case RK::First:
      result = hasIntersection(r.a);
      break;
    case RK::Through:
      result = hasIntersection(r.b);
      break;
    default:
      break;
    }
    intersections[regex] = result;
    return result;
  }

  /// Whether one or more further letters can complete a match of `regex`. Only
  /// an intersection can want two different lengths; every other constructor
  /// has already reduced a regex without a match to Fail.
  bool matchable(int regex) {
    if (regex == failRegex || regex == emptyRegex)
      return false;
    if (!hasIntersection(regex))
      return true;
    SmallVector<int> chain;
    llvm::DenseSet<int> seen;
    bool result = false;
    for (int current = regex;
         current != failRegex && seen.insert(current).second;) {
      auto known = matchableRegexes.find(current);
      if (known != matchableRegexes.end()) {
        result = known->second;
        break;
      }
      chain.push_back(current);
      current = deriveSatisfied(current);
      // Keep the attempt running when the search takes too long.
      if (matchSearch == 0)
        return true;
      if (nullable(current)) {
        result = true;
        break;
      }
    }
    for (int visited : chain)
      matchableRegexes[visited] = result;
    return result;
  }

  int derive(int regex, const Valuation &letter) {
    if (!spend())
      return failRegex;
    Regex r = regexes[regex];
    switch (r.kind) {
    case RK::Fail:
    case RK::Empty:
      return failRegex;
    case RK::Any:
      return emptyRegex;
    case RK::Atom:
      return letter[r.a] ? emptyRegex : failRegex;
    case RK::NotAtom:
      return letter[r.a] ? failRegex : emptyRegex;
    case RK::Or:
      return rOr(derive(r.a, letter), derive(r.b, letter));
    case RK::Cat: {
      int left = rCat(derive(r.a, letter), r.b);
      return nullable(r.a) ? rOr(left, derive(r.b, letter)) : left;
    }
    case RK::Fuse: {
      // A match of the left that ends on this letter shares it with the right.
      int derived = derive(r.a, letter);
      int left = rFuse(derived, r.b);
      return nullable(derived) ? rOr(left, derive(r.b, letter)) : left;
    }
    case RK::Star:
      return rCat(derive(r.a, letter), regex);
    case RK::Inter:
      return rInter(derive(r.a, letter), derive(r.b, letter));
    case RK::First: {
      // F.5.2: first_match ends with its first match.
      int derived = derive(r.a, letter);
      return nullable(derived) ? emptyRegex : rFirst(derived);
    }
    case RK::Through:
      return letter[r.a] ? rThrough(r.a, derive(r.b, letter)) : failRegex;
    }
    return failRegex;
  }

  bool isTrue(int part) const { return part == pass || part == vacuous; }
  bool isFalse(int part) const { return part == fail || part == vacuousFail; }

  /// Whether the letters so far already make `formula` nonvacuous (16.14.8), of
  /// which an And keeps a Pass and an Or a Fail among its operands.
  ///
  /// An attempt that succeeds is judged by the letters up to that tick, even if
  /// an operand is still open that later letters would make nonvacuous, as in
  /// `((a ##1 1) |-> b) or (c |-> d)` when c is 0. 16.14.8 and F.5.3.3 take the
  /// whole word and do not say when the vacuity has to be known, but the pass
  /// statement belongs to the time step in which the attempt succeeds
  /// (16.14.3), so it cannot wait for that operand.
  bool isNonvacuous(int formula) {
    if (!spend())
      return false;
    const Formula &f = formulas[formula];
    switch (f.kind) {
    case FK::Pass:
    case FK::Fail:
    // A sequence always is.
    case FK::Sequence:
      return true;
    case FK::And:
    case FK::Or:
      return llvm::any_of(f.operands,
                          [&](int operand) { return isNonvacuous(operand); });
    case FK::Iff:
      return isNonvacuous(f.a) || isNonvacuous(f.b);
    case FK::Not:
      return isNonvacuous(f.a);
    case FK::Abort:
      return isNonvacuous(f.b);
    case FK::Implies:
      return isTrue(decideAtEnd(f.a)) && isNonvacuous(f.a) && isNonvacuous(f.b);
    case FK::Chain: {
      for (size_t i = 0; i != f.operands.size(); i += 2) {
        int link = f.operands[i], operand = f.operands[i + 1];
        if (isNonvacuous(operand))
          return true;
        if (link != LinkCount &&
            isTrue(decideAtEnd(operand)) != (link == LinkAnd))
          return false;
      }
      return isNonvacuous(f.a);
    }
    default:
      return false;
    }
  }

  /// Whether `formula` is nonvacuous whatever letters follow.
  bool staysNonvacuous(int formula) {
    if (!spend())
      return false;
    const Formula &f = formulas[formula];
    switch (f.kind) {
    case FK::Pass:
    case FK::Fail:
    case FK::Sequence:
      return true;
    case FK::And:
    case FK::Or:
      return llvm::any_of(
          f.operands, [&](int operand) { return staysNonvacuous(operand); });
    case FK::Iff:
      return staysNonvacuous(f.a) || staysNonvacuous(f.b);
    case FK::Not:
      return staysNonvacuous(f.a);
    default:
      return false;
    }
  }

  /// `formula` as an operand of an And or an Or that is nonvacuous already,
  /// where its own marks no longer count. Without this an until would nest
  /// them.
  int dropMarks(int formula) {
    if (!spend())
      return formula;
    Formula f = formulas[formula];
    switch (f.kind) {
    case FK::And:
    case FK::Or: {
      SmallVector<int> operands;
      for (int operand : f.operands)
        if (operand != pass && operand != fail)
          operands.push_back(dropMarks(operand));
      return f.kind == FK::And ? fAnd(operands) : fOr(operands);
    }
    case FK::Iff:
      return fIff(dropMarks(f.a), dropMarks(f.b));
    case FK::Not:
      return fNot(dropMarks(f.a));
    case FK::Abort:
      return fAbort(f.a, dropMarks(f.b), f.c);
    case FK::Chain:
      return joinLinks(f.operands, f.a);
    default:
      return formula;
    }
  }
  /// The result of a Chain of `links` and `rest`, without its vacuity.
  int joinLinks(ArrayRef<int> links, int rest) {
    auto unmarked = [&](int formula) {
      return classifyVacuity ? dropMarks(formula) : formula;
    };
    int result = unmarked(rest);
    for (; !links.empty(); links = links.drop_back(2)) {
      int operand = unmarked(links.back());
      if (links[links.size() - 2] == LinkAnd)
        result = fAnd({operand, result});
      else if (links[links.size() - 2] == LinkOr)
        result = fOr({operand, result});
    }
    return result;
  }
  /// Record in the operands of an And or an Or that it is nonvacuous.
  void mark(std::vector<int> &operands, int with) {
    if (classifyVacuity) {
      FK kind = with == pass ? FK::And : FK::Or;
      std::vector<int> unmarked;
      for (int operand : operands) {
        int dropped = dropMarks(operand);
        if (formulas[dropped].kind == kind)
          llvm::append_range(unmarked, formulas[dropped].operands);
        else
          unmarked.push_back(dropped);
      }
      operands = std::move(unmarked);
    }
    operands.push_back(with);
  }

  // Property constructors.
  int fAnd(ArrayRef<int> parts) {
    if (!spend(parts.size()))
      return fail;
    std::vector<int> operands;
    bool nonvacuous = false;
    bool pending = false;
    if (llvm::any_of(parts, [&](int part) { return isFalse(part); }))
      return llvm::any_of(parts, [&](int part) { return isNonvacuous(part); })
                 ? fail
                 : vacuousFail;
    for (int part : parts) {
      if (part == vacuous)
        continue;
      if (part == pass) {
        nonvacuous = true;
        continue;
      }
      pending = true;
      if (formulas[part].kind == FK::And) {
        for (int nested : formulas[part].operands) {
          if (nested == pass)
            nonvacuous = true;
          else
            operands.push_back(nested);
        }
      } else {
        operands.push_back(part);
      }
    }
    if (!pending)
      return nonvacuous ? pass : vacuous;
    if (nonvacuous)
      mark(operands, pass);
    spend(operands.size());
    llvm::sort(operands);
    operands.erase(std::unique(operands.begin(), operands.end()),
                   operands.end());
    if (operands.size() == 1)
      return operands.front();
    Formula formula{FK::And};
    formula.operands = std::move(operands);
    return intern(std::move(formula));
  }
  int fOr(ArrayRef<int> parts) {
    if (!spend(parts.size()))
      return fail;
    std::vector<int> operands;
    bool nonvacuous = false;
    // F.5.3: a disjunct that holds decides the disjunction. The others make it
    // nonvacuous as far as they have come.
    if (llvm::any_of(parts, [&](int part) { return isTrue(part); }))
      return llvm::is_contained(parts, pass) ||
                     (classifyVacuity &&
                      llvm::any_of(
                          parts, [&](int part) { return isNonvacuous(part); }))
                 ? pass
                 : vacuous;
    for (int part : parts) {
      if (isFalse(part)) {
        nonvacuous |= part == fail;
        continue;
      }
      if (formulas[part].kind == FK::Or) {
        for (int nested : formulas[part].operands) {
          if (nested == fail)
            nonvacuous = true;
          else
            operands.push_back(nested);
        }
      } else {
        operands.push_back(part);
      }
    }
    if (operands.empty())
      return nonvacuous ? fail : vacuousFail;
    if (nonvacuous && classifyVacuity)
      mark(operands, fail);
    spend(operands.size());
    llvm::sort(operands);
    operands.erase(std::unique(operands.begin(), operands.end()),
                   operands.end());
    if (operands.size() == 1)
      return operands.front();
    Formula formula{FK::Or};
    formula.operands = std::move(operands);
    return intern(std::move(formula));
  }
  int fNot(int part) {
    if (isFalse(part))
      return part == fail ? pass : vacuous;
    if (holds(part))
      return isNonvacuous(part) ? fail : vacuousFail;
    if (formulas[part].kind == FK::Not)
      return formulas[part].a;
    return intern({FK::Not, part});
  }
  /// `part` as an operand that does not make its operator nonvacuous.
  int fVacuous(int part) {
    if (!classifyVacuity)
      return part;
    if (isFalse(part))
      return vacuousFail;
    if (holds(part))
      return vacuous;
    if (formulas[part].kind == FK::Vacuous)
      return part;
    return intern({FK::Vacuous, dropMarks(part)});
  }
  /// 16.14.8 z: an implies is nonvacuous only when its left operand holds.
  int fImplies(int left, int right) {
    if (!classifyVacuity)
      return fOr({fNot(left), right});
    if (isFalse(left))
      return vacuous;
    if (left == pass)
      return right;
    Formula formula{FK::Implies, left, right};
    // Its left operand still decides the vacuity, which counts when the
    // enclosing operator has its result.
    if (reportVacuity && right == pass && !holds(left))
      return intern(std::move(formula));
    if (isTrue(right) || (holds(left) && isFalse(right))) {
      bool nonvacuous = isTrue(decideAtEnd(left)) && isNonvacuous(left) &&
                        isNonvacuous(right);
      return isTrue(right) ? (nonvacuous ? pass : vacuous)
                           : (nonvacuous ? fail : vacuousFail);
    }
    return intern(std::move(formula));
  }

  /// 16.14.8 aa: an iff is nonvacuous when either operand is. An operand can
  /// still become vacuous until its own result is there, which an abort decides
  /// (16.14.8 ab to ae), so nothing is recorded of it before.
  int fIff(int left, int right) {
    if (!classifyVacuity)
      return fOr({fAnd({left, right}), fAnd({fNot(left), fNot(right)})});
    auto isDecided = [&](int part) { return isFalse(part) || holds(part); };
    if (!isDecided(left))
      std::swap(left, right);
    if (!isDecided(left)) {
      auto [first, second] = std::minmax(left, right);
      return intern({FK::Iff, first, second});
    }
    int rest = isFalse(left) ? fNot(right) : right;
    return isNonvacuous(left) ? fAnd({rest, pass}) : rest;
  }

  /// The operator that `rest` is from the next tick on, after the operands in
  /// `links` (a Link and a formula by turns) at the ticks so far.
  int fChain(std::vector<int> links, int rest) {
    if (!classifyVacuity)
      return joinLinks(links, rest);
    if (formulas[rest].kind == FK::Chain) {
      llvm::append_range(links, formulas[rest].operands);
      rest = formulas[rest].a;
    }
    std::vector<int> operands;
    llvm::DenseSet<int> counted, passing, failing;
    for (size_t i = 0; i != links.size(); i += 2) {
      if (!spend())
        return fail;
      int link = links[i], operand = links[i + 1];
      // From here on nothing can make the operator vacuous again.
      if (staysNonvacuous(operand)) {
        rest =
            fAnd({joinLinks(ArrayRef<int>(links).drop_front(i), rest), pass});
        if (isFalse(rest))
          rest = fail;
        break;
      }
      // What follows an operand is reached with one result of it only, so the
      // same operand at a later tick adds nothing.
      bool passes = isTrue(operand) || passing.contains(operand);
      bool fails = isFalse(operand) || failing.contains(operand);
      if (link == LinkCount) {
        if (passes || fails || !counted.insert(operand).second)
          continue;
      } else if (passes || fails) {
        if (passes == (link == LinkAnd))
          continue;
        rest = passes ? vacuous : vacuousFail;
        break;
      } else {
        (link == LinkAnd ? passing : failing).insert(operand);
      }
      operands.push_back(link);
      operands.push_back(operand);
    }
    // The last operand alone has the result of an And with true and of an Or
    // with false.
    while (!operands.empty() &&
           ((operands[operands.size() - 2] == LinkAnd && rest == vacuous) ||
            (operands[operands.size() - 2] == LinkOr && rest == vacuousFail))) {
      rest = operands.back();
      operands.resize(operands.size() - 2);
      if (formulas[rest].kind == FK::Chain)
        return fChain(std::move(operands), rest);
    }
    if (operands.empty())
      return rest;
    // A result that no operand before it can change is there at once.
    bool decided = isTrue(rest) || isFalse(rest), result = isTrue(rest);
    for (size_t i = 0; i != operands.size(); i += 2)
      decided &= operands[i] == LinkCount || (operands[i] == LinkOr) == result;
    Formula formula{FK::Chain, rest};
    formula.operands = std::move(operands);
    int chain = intern(std::move(formula));
    if (!decided)
      return chain;
    bool nonvacuous = isNonvacuous(chain);
    return result ? (nonvacuous ? pass : vacuous)
                  : (nonvacuous ? fail : vacuousFail);
  }
  /// `transform` applied to every operand of the Chain `chain`.
  int mapChain(const Formula &chain, llvm::function_ref<int(int)> transform) {
    std::vector<int> links = chain.operands;
    for (size_t i = 1; i < links.size(); i += 2)
      links[i] = transform(links[i]);
    return fChain(std::move(links), transform(chain.a));
  }

  /// F.5.3.2: whether `formula` holds strongly, whatever letters follow.
  bool holds(int formula) { return isDecided(formula, true); }
  /// F.5.3.2: whether `formula` fails, whatever letters follow.
  bool fails(int formula) { return isDecided(formula, false); }

  /// Whether `formula` has the result `value` whatever letters follow: true if
  /// it holds over letters that satisfy no Boolean expression, and false if it
  /// does not hold over letters that satisfy each one.
  bool isDecided(int formula, bool value) {
    if (isTrue(formula) || isFalse(formula))
      return isTrue(formula) == value;
    // The recursion can grow the map.
    auto &decided = value ? decidedTrue : decidedFalse;
    auto known = decided.find(formula);
    if (known != decided.end())
      return known->second;
    const Formula &f = formulas[formula];
    auto both = [&](int left, int right) {
      return isDecided(left, value) && isDecided(right, value);
    };
    auto either = [&](int left, int right) {
      return isDecided(left, value) || isDecided(right, value);
    };
    auto operandDecided = [&](int operand) {
      return isDecided(operand, value);
    };
    bool result = false;
    switch (f.kind) {
    case FK::Abort:
      result = isDecided(f.b, value);
      break;
    case FK::Trigger:
      // Its antecedent may never match.
      result = value && holds(f.b);
      break;
    case FK::Next:
    case FK::Await:
    case FK::Always:
    case FK::SEventually:
    case FK::Vacuous:
      result = isDecided(f.a, value);
      break;
    case FK::Not:
      result = isDecided(f.a, !value);
      break;
    case FK::And:
      result = value ? llvm::all_of(f.operands, operandDecided)
                     : llvm::any_of(f.operands, operandDecided);
      break;
    case FK::Or:
      result = value ? llvm::any_of(f.operands, operandDecided)
                     : llvm::all_of(f.operands, operandDecided);
      break;
    case FK::Implies:
      result = value ? fails(f.a) || holds(f.b) : holds(f.a) && fails(f.b);
      break;
    case FK::Iff:
      result = value ? (holds(f.a) && holds(f.b)) || (fails(f.a) && fails(f.b))
                     : (holds(f.a) && fails(f.b)) || (fails(f.a) && holds(f.b));
      break;
    case FK::If:
      result = value && both(f.b, f.c);
      break;
    case FK::Until: {
      // With an endless word of one letter, until_with needs both operands
      // once and a weak operator can hold by its left operand alone.
      bool strong = (f.c & 1) != 0, with = (f.c & 2) != 0;
      if (!strong)
        result = with    ? isDecided(f.a, value)
                 : value ? either(f.a, f.b)
                         : both(f.a, f.b);
      else if (with)
        result = value ? both(f.a, f.b) : either(f.a, f.b);
      else
        result = isDecided(f.b, value);
      break;
    }
    case FK::Chain: {
      result = isDecided(f.a, value);
      for (size_t i = f.operands.size(); i != 0; i -= 2) {
        int link = f.operands[i - 2], operand = f.operands[i - 1];
        if (link == LinkCount)
          continue;
        result = (link == LinkAnd) == value
                     ? result && isDecided(operand, value)
                     : result || isDecided(operand, value);
      }
      break;
    }
    default:
      break;
    }
    decided[formula] = result;
    return result;
  }

  /// The result of an abort property whose condition holds (16.12.14). By
  /// F.5.3.1, the abort takes the letters from here on for ones that satisfy
  /// each Boolean expression for an accept and none for a reject, so an operand
  /// that is decided whatever they are keeps its result.
  int abortResult(int part, int flags) {
    bool accept = (flags & 1) != 0;
    return (accept ? !fails(part) : holds(part)) ? vacuous : vacuousFail;
  }

  /// F.5.3.1: an attempt that holds strongly has passed, so that no abort or
  /// disable after this letter can take the result away. An implication whose
  /// consequent always holds has then not seen its antecedent match, which
  /// makes the pass vacuous (16.14.8).
  int settle(int formula) {
    // Where outcomes tell vacuity, an operand that always fails can stay as it
    // is to tell its own, so the constructors do not see that it fails.
    if (reportVacuity && fails(formula))
      return isNonvacuous(formula) ? fail : vacuousFail;
    if (!holds(formula))
      return formula;
    return isNonvacuous(formula) ? pass : vacuous;
  }

  // The temporal operators over operands whose result no letter can change. The
  // same letters that decide the operand at a later tick decide it here
  // (F.5.3).
  int fNext(int part, bool strong) {
    // The result is there before the next clock event, which is what would make
    // it nonvacuous (16.14.8).
    if (isFalse(part))
      return reportVacuity ? vacuousFail : part;
    if (isTrue(part))
      return reportVacuity ? vacuous : part;
    return intern({FK::Next, part, strong ? 1 : 0});
  }
  int fAlways(int part) {
    if (isFalse(part) || isTrue(part))
      return part;
    return intern({FK::Always, part});
  }
  int fEventually(int part) {
    if (isFalse(part) || isTrue(part))
      return part;
    return intern({FK::SEventually, part});
  }
  /// Bit 0 of `flags` is s_until, bit 1 is until_with (16.12.12).
  int fUntil(int left, int right, int flags) {
    bool strong = (flags & 1) != 0, with = (flags & 2) != 0;
    // 16.14.8 x, y: only the left operand of an until_with makes it nonvacuous.
    // The derivation in F.3.4.3.8 would count the right one too, but F.5.3.3
    // unrolls a derivation just for operators that no rule describes.
    int counted = right;
    if (with)
      right = fVacuous(right);
    if (isFalse(left))
      return with ? left : fOr({left, right});
    if (isFalse(right)) {
      if (strong)
        return counted;
      int always = fAlways(left);
      return classifyVacuity && right == fail ? fAnd({always, pass}) : always;
    }
    if (with && isTrue(right))
      return fAnd({left, right});
    // The other operand can still make the operator nonvacuous (16.14.8 v, w).
    auto decides = [&](int operand) {
      return operand == pass ||
             (operand == vacuous && (with || !reportVacuity));
    };
    if (decides(right))
      return right;
    if (decides(left) && !strong)
      return left;
    return intern({FK::Until, left, right, flags});
  }
  int fAbort(int atom, int part, int flags) {
    if (isFalse(part) || isTrue(part))
      return part;
    return intern({FK::Abort, atom, part, flags});
  }
  int fIf(int atom, int whenTrue, int whenFalse) {
    if (whenTrue == whenFalse && isTrue(whenTrue))
      return whenTrue;
    return intern({FK::If, atom, whenTrue, whenFalse});
  }
  // F.5.3.2: an attempt has failed when letters that satisfy every Boolean
  // expression would not let it hold, and has passed when letters that satisfy
  // none would. The first is a sequence that nothing can complete, the second
  // an implication whose antecedent nothing can complete.
  int fSequence(int regex, bool strong) {
    if (!matchable(regex))
      return fail;
    return intern({FK::Sequence, regex, strong ? 1 : 0});
  }
  int fTrigger(int regex, int consequent) {
    // Without another match, no more obligations can start.
    if (!matchable(regex))
      return vacuous;
    return intern({FK::Trigger, regex, consequent});
  }

  /// The formula after `letter`.
  int step(int formula, const Valuation &letter) {
    if (!spend())
      return fail;
    int next = computeStep(formula, letter);
    // An implies that waits for its left operand (see fImplies).
    if (formulas[next].kind == FK::Implies && formulas[next].b == pass)
      return next;
    return settle(next);
  }

  int computeStep(int formula, const Valuation &letter) {
    Formula f = formulas[formula];
    switch (f.kind) {
    case FK::PassVacuous:
    case FK::Pass:
    case FK::Fail:
    case FK::FailVacuous:
      return formula;
    case FK::Sequence: {
      int derived = derive(f.a, letter);
      if (nullable(derived))
        return pass;
      return derived == failRegex ? fail : fSequence(derived, f.b != 0);
    }
    case FK::Trigger: {
      // F.5.3: the consequent starts on the letter that ends each match.
      int derived = derive(f.a, letter);
      int pending = fTrigger(derived, f.b);
      return nullable(derived) ? fAnd({step(f.b, letter), pending}) : pending;
    }
    case FK::And: {
      SmallVector<int> parts;
      for (int operand : f.operands)
        parts.push_back(step(operand, letter));
      return fAnd(parts);
    }
    case FK::Or: {
      SmallVector<int> parts;
      for (int operand : f.operands)
        parts.push_back(step(operand, letter));
      return fOr(parts);
    }
    case FK::Implies:
      return fImplies(step(f.a, letter), step(f.b, letter));
    case FK::Iff:
      return fIff(step(f.a, letter), step(f.b, letter));
    case FK::Not:
      return fNot(step(f.a, letter));
    case FK::Vacuous:
      return fVacuous(step(f.a, letter));
    case FK::Next:
      return intern({FK::Await, f.a, f.b});
    case FK::Await:
      return step(f.a, letter);
    case FK::Always:
      return fChain({LinkAnd, step(f.a, letter)}, formula);
    case FK::SEventually:
      return fChain({LinkOr, step(f.a, letter)}, formula);
    case FK::Until: {
      int left = step(f.a, letter);
      int right = step(f.b, letter);
      if ((f.c & 2) && !classifyVacuity)
        return fOr({fAnd({left, right}), fAnd({left, formula})});
      if (f.c & 2)
        return fChain({LinkAnd, left, LinkOr, right}, formula);
      return fChain({LinkCount, left, LinkOr, right, LinkAnd, left}, formula);
    }
    case FK::Chain:
      return mapChain(f, [&](int operand) { return step(operand, letter); });
    case FK::If:
      return step(letter[f.a] ? f.b : f.c, letter);
    case FK::Abort: {
      // 16.12.14: the abort condition decides the property as soon as it holds.
      if (letter[f.a])
        return abortResult(f.b, f.c);
      return fAbort(f.a, step(f.b, letter), f.c);
    }
    case FK::Call:
      return step(callBodies[f.a], letter);
    }
    return fail;
  }

  /// Apply every active asynchronous condition to one Preponed sample
  /// (IEEE 1800-2023 16.12.14, LRM 29696–29710 and 29746–29764).
  /// Check the enclosing abort before deciding its operand. A trigger's
  /// consequent and a nexttime operand have not started yet.
  int fire(int formula, const Valuation &letter) {
    Formula f = formulas[formula];
    switch (f.kind) {
    case FK::And: {
      SmallVector<int> parts;
      for (int operand : f.operands)
        parts.push_back(fire(operand, letter));
      return fAnd(parts);
    }
    case FK::Or: {
      SmallVector<int> parts;
      for (int operand : f.operands)
        parts.push_back(fire(operand, letter));
      return fOr(parts);
    }
    case FK::Implies:
      return fImplies(fire(f.a, letter), fire(f.b, letter));
    case FK::Iff:
      return fIff(fire(f.a, letter), fire(f.b, letter));
    case FK::Not:
      return fNot(fire(f.a, letter));
    case FK::Vacuous:
      return fVacuous(fire(f.a, letter));
    case FK::Abort: {
      if ((f.c & 2) != 0 && letter[f.a])
        return abortResult(f.b, f.c);
      return fAbort(f.a, fire(f.b, letter), f.c);
    }
    case FK::Chain:
      return mapChain(f, [&](int operand) { return fire(operand, letter); });
    default:
      return formula;
    }
  }

  void collectActiveAbortAtoms(int formula, llvm::DenseSet<int> &seen,
                               SmallVectorImpl<int> &active) {
    const Formula &state = formulas[formula];
    switch (state.kind) {
    case FK::And:
    case FK::Or:
      for (int operand : state.operands)
        collectActiveAbortAtoms(operand, seen, active);
      break;
    case FK::Implies:
    case FK::Iff:
      collectActiveAbortAtoms(state.a, seen, active);
      collectActiveAbortAtoms(state.b, seen, active);
      break;
    case FK::Not:
    case FK::Vacuous:
      collectActiveAbortAtoms(state.a, seen, active);
      break;
    case FK::Abort:
      if ((state.c & 2) != 0 && seen.insert(state.a).second)
        active.push_back(state.a);
      collectActiveAbortAtoms(state.b, seen, active);
      break;
    case FK::Chain:
      for (size_t i = 1; i < state.operands.size(); i += 2)
        collectActiveAbortAtoms(state.operands[i], seen, active);
      collectActiveAbortAtoms(state.a, seen, active);
      break;
    default:
      break;
    }
  }

  /// F.5.3: an attempt still pending when the word ends holds unless a strong
  /// operator still needs a letter. It is vacuous when no operand has had the
  /// chance to be nonvacuous (16.14.8): no end point of an antecedent, no
  /// further clock event for nexttime. A result that an operand has already
  /// reached stands in the enclosing And. Returns pass, vacuous or fail.
  int decideAtEnd(int formula) {
    const Formula &f = formulas[formula];
    switch (f.kind) {
    case FK::PassVacuous:
    case FK::Pass:
    case FK::Fail:
    case FK::FailVacuous:
      return formula;
    case FK::Sequence:
      return f.b == 0 ? pass : fail;
    case FK::Next:
    case FK::Await:
      return f.b == 0 ? vacuous : vacuousFail;
    case FK::SEventually:
      return vacuousFail;
    case FK::Until:
      return (f.c & 1) == 0 ? vacuous : vacuousFail;
    case FK::And: {
      SmallVector<int> parts;
      for (int operand : f.operands)
        parts.push_back(decideAtEnd(operand));
      return fAnd(parts);
    }
    case FK::Or: {
      SmallVector<int> parts;
      for (int operand : f.operands)
        parts.push_back(decideAtEnd(operand));
      return fOr(parts);
    }
    case FK::Implies:
      return fImplies(decideAtEnd(f.a), decideAtEnd(f.b));
    case FK::Iff:
      return fIff(decideAtEnd(f.a), decideAtEnd(f.b));
    case FK::Not:
      return fNot(decideAtEnd(f.a));
    case FK::Vacuous:
      return fVacuous(decideAtEnd(f.a));
    case FK::Abort:
      return decideAtEnd(f.b);
    case FK::Chain:
      return mapChain(f, [&](int operand) { return decideAtEnd(operand); });
    case FK::Trigger:
    case FK::Always:
    // No attempt waits in a property that has not seen its first letter.
    case FK::If:
    case FK::Call:
      return vacuous;
    }
    return vacuous;
  }

  void collectRegexAtoms(int regex, llvm::DenseSet<int> &seen,
                         llvm::DenseSet<int> &visited,
                         SmallVectorImpl<int> &result) {
    // The alternatives of a range share most of their tails.
    if (!visited.insert(~regex).second)
      return;
    const Regex &r = regexes[regex];
    switch (r.kind) {
    case RK::Fail:
    case RK::Empty:
    case RK::Any:
      return;
    case RK::Atom:
    case RK::NotAtom:
      if (seen.insert(r.a).second)
        result.push_back(r.a);
      return;
    case RK::Through:
      if (seen.insert(r.a).second)
        result.push_back(r.a);
      collectRegexAtoms(r.b, seen, visited, result);
      return;
    case RK::Star:
    case RK::First:
      collectRegexAtoms(r.a, seen, visited, result);
      return;
    case RK::Cat:
    case RK::Fuse:
    case RK::Or:
    case RK::Inter:
      collectRegexAtoms(r.a, seen, visited, result);
      collectRegexAtoms(r.b, seen, visited, result);
      return;
    }
  }
  /// The atoms the next letter of `formula` can depend on. `visited` has the
  /// formulas, and the regexes as the complement of their number.
  void collectAtoms(int formula, llvm::DenseSet<int> &seen,
                    llvm::DenseSet<int> &visited, SmallVectorImpl<int> &result) {
    if (!visited.insert(formula).second)
      return;
    const Formula &f = formulas[formula];
    switch (f.kind) {
    case FK::PassVacuous:
    case FK::Pass:
    case FK::Fail:
    case FK::FailVacuous:
    case FK::Next:
      return;
    case FK::Sequence:
      collectRegexAtoms(f.a, seen, visited, result);
      return;
    case FK::Trigger:
      collectRegexAtoms(f.a, seen, visited, result);
      collectAtoms(f.b, seen, visited, result);
      return;
    case FK::And:
    case FK::Or:
      for (int operand : f.operands)
        collectAtoms(operand, seen, visited, result);
      return;
    case FK::Not:
    case FK::Vacuous:
    case FK::Await:
    case FK::Always:
    case FK::SEventually:
      collectAtoms(f.a, seen, visited, result);
      return;
    case FK::Implies:
    case FK::Iff:
    case FK::Until:
      collectAtoms(f.a, seen, visited, result);
      collectAtoms(f.b, seen, visited, result);
      return;
    case FK::If:
      if (seen.insert(f.a).second)
        result.push_back(f.a);
      collectAtoms(f.b, seen, visited, result);
      collectAtoms(f.c, seen, visited, result);
      return;
    case FK::Abort:
      if (seen.insert(f.a).second)
        result.push_back(f.a);
      collectAtoms(f.b, seen, visited, result);
      return;
    case FK::Call:
      collectAtoms(callBodies[f.a], seen, visited, result);
      return;
    case FK::Chain:
      for (size_t i = 1; i < f.operands.size(); i += 2)
        collectAtoms(f.operands[i], seen, visited, result);
      collectAtoms(f.a, seen, visited, result);
      return;
    }
  }

  // Building from the semantic operations.
  FailureOr<int> buildSequence(Operation *operation);
  FailureOr<int> buildProperty(Operation *operation);
  FailureOr<int> buildBooleanOperand(Operation *operation);
  bool isProperty(Operation *operation);
  FailureOr<int> applyRepetition(semantic::SVSimpleAssertionExprOp simple,
                                 int body);
  FailureOr<int> buildInstanceProperty(
      semantic::SVAssertionInstanceExpressionOp instance);
  FailureOr<int> buildTemporalUnary(semantic::SVUnaryAssertionExprOp unary);
};

/// Whether two actual arguments are the same expression, ignoring source facts.
static bool sameExpression(Operation *left, Operation *right) {
  if (left->getName() != right->getName())
    return false;
  for (StringRef name : {"referenced_path", "constant_value", "operator_kind",
                         "callee_name"})
    if (left->getAttr(name) != right->getAttr(name))
      return false;
  SmallVector<Operation *> leftChildren = getChildren(left);
  SmallVector<Operation *> rightChildren = getChildren(right);
  if (leftChildren.size() != rightChildren.size())
    return false;
  for (auto [l, r] : llvm::zip_equal(leftChildren, rightChildren))
    if (!sameExpression(l, r))
      return false;
  return true;
}

bool Compiler::isProperty(Operation *operation) {
  if (auto instance =
          dyn_cast<semantic::SVAssertionInstanceExpressionOp>(operation)) {
    if (instance.getIsRecursiveProperty() || !instance.getHasExpandedBody())
      return true;
    return isProperty(getChildren(instance).front());
  }
  if (auto simple = dyn_cast<semantic::SVSimpleAssertionExprOp>(operation)) {
    SmallVector<Operation *> children = getChildren(simple);
    return children.size() == 1 &&
           isa<semantic::SVAssertionInstanceExpressionOp>(children.front()) &&
           isProperty(children.front());
  }
  if (auto clocking = dyn_cast<semantic::SVClockingAssertionExprOp>(operation))
    return isProperty(getChildren(clocking).back());
  if (auto binary = dyn_cast<semantic::SVBinaryAssertionExprOp>(operation)) {
    switch (binary.getOperatorKind()) {
    case SVAssertionBinaryOperator::And:
    case SVAssertionBinaryOperator::Or: {
      SmallVector<Operation *> operands = getChildren(binary);
      return isProperty(operands.front()) || isProperty(operands.back());
    }
    case SVAssertionBinaryOperator::Intersect:
    case SVAssertionBinaryOperator::Throughout:
    case SVAssertionBinaryOperator::Within:
      return false;
    default:
      return true;
    }
  }
  return isa<semantic::SVUnaryAssertionExprOp,
             semantic::SVConditionalAssertionExprOp,
             semantic::SVStrongWeakAssertionExprOp,
             semantic::SVAbortAssertionExprOp,
             semantic::SVDisableIffAssertionExprOp>(operation);
}

FailureOr<int> Compiler::applyRepetition(semantic::SVSimpleAssertionExprOp simple,
                                         int body) {
  if (!simple.getHasRepetition())
    return body;
  int64_t minimum = simple.getRepetitionMin().value_or(0);
  std::optional<int64_t> maximum;
  if (!simple.getRepetitionIsUnbounded())
    maximum = simple.getRepetitionMax().value_or(minimum);
  if (minimum > kMaxExpansion || (maximum && *maximum > kMaxExpansion))
    return rejectSize(simple, "a repetition of more than " +
                                  Twine(kMaxExpansion) +
                                  " times in this property is not supported");
  if (simple.getRepetitionKind() ==
      semantic::SVSequenceRepetitionKind::Consecutive)
    return rRepeat(body, minimum, maximum);
  // 16.9.2: goto and nonconsecutive repetition apply to one Boolean.
  SmallVector<Operation *> children = getChildren(simple);
  if (isa<semantic::SVAssertionInstanceExpressionOp>(children.front()))
    return reject(simple, "goto and nonconsecutive repetition require a Boolean");
  int gap = rNot(children.front());
  int occurrence = rCat(rStar(gap), body);
  int repeated = rRepeat(occurrence, minimum, maximum);
  if (simple.getRepetitionKind() == semantic::SVSequenceRepetitionKind::GoTo)
    return repeated;
  return rCat(repeated, rStar(gap));
}

FailureOr<int> Compiler::buildSequence(Operation *operation) {
  if (auto instance =
          dyn_cast<semantic::SVAssertionInstanceExpressionOp>(operation)) {
    if (instance.getLocalVariableCount() != 0)
      return reject(instance, "property automaton has no local variables");
    if (!instance.getHasExpandedBody())
      return reject(instance, "sequence instance has no expanded body");
    return buildSequence(getChildren(instance).front());
  }
  if (auto clocking = dyn_cast<semantic::SVClockingAssertionExprOp>(operation)) {
    SmallVector<Operation *> children = getChildren(clocking);
    if (!sameClock(children.front()))
      return reject(clocking,
                    "property automaton requires one clock for the property");
    return buildSequence(children.back());
  }
  if (auto simple = dyn_cast<semantic::SVSimpleAssertionExprOp>(operation)) {
    SmallVector<Operation *> children = getChildren(simple);
    if (children.size() != 1)
      return reject(simple, "malformed simple sequence");
    int body;
    if (isa<semantic::SVAssertionInstanceExpressionOp>(children.front())) {
      FailureOr<int> nested = buildSequence(children.front());
      if (failed(nested))
        return failure();
      body = *nested;
    } else {
      body = rAtom(atomOf(children.front()));
    }
    return applyRepetition(simple, body);
  }
  if (auto concat = dyn_cast<semantic::SVSequenceConcatExprOp>(operation)) {
    SmallVector<Operation *> children = getChildren(concat);
    ArrayAttr delays = concat.getDelays();
    if (children.empty() || delays.size() != children.size())
      return reject(concat, "malformed sequence concatenation");
    std::optional<int> result;
    for (auto [index, child] : llvm::enumerate(children)) {
      auto delay = cast<DictionaryAttr>(delays[index]);
      int64_t minimum = delay.getAs<IntegerAttr>("min").getInt();
      bool unbounded = delay.getAs<BoolAttr>("is_unbounded").getValue();
      int64_t maximum =
          unbounded ? minimum : delay.getAs<IntegerAttr>("max").getInt();
      if (minimum > kMaxExpansion || (!unbounded && maximum > kMaxExpansion))
        return rejectSize(concat, "a delay of more than " +
                                      Twine(kMaxExpansion) +
                                      " ticks in this property is not "
                                      "supported");
      FailureOr<int> nested = buildSequence(child);
      if (failed(nested))
        return failure();
      // A delay of `count` skips that many letters before the next element, one
      // less after a left operand, which ends on the letter before them
      // (F.3.4.2). ##[m:n] is ##m with up to n - m letters more, each of them
      // optional, so that the size grows with n and not with its square.
      int64_t skipped = minimum;
      int combined = failRegex;
      if (result && minimum == 0)
        combined = rFuse(*result, *nested);
      else if (result)
        --skipped;
      int more = *nested;
      if (unbounded)
        more = rCat(rStar(anyRegex), *nested);
      else
        for (int64_t count = std::max<int64_t>(minimum, result ? 1 : 0);
             count < maximum; ++count)
          more = rOr(*nested, rCat(anyRegex, more));
      int following = rCat(rRepeat(anyRegex, skipped, skipped), more);
      if (!result)
        combined = following;
      else if (unbounded || maximum != 0)
        combined = rOr(combined, rCat(*result, following));
      result = combined;
    }
    return *result;
  }
  if (auto binary = dyn_cast<semantic::SVBinaryAssertionExprOp>(operation)) {
    SmallVector<Operation *> operands = getChildren(binary);
    if (operands.size() != 2)
      return reject(binary, "malformed binary sequence");
    SVAssertionBinaryOperator kind = binary.getOperatorKind();
    if (kind == SVAssertionBinaryOperator::Throughout) {
      FailureOr<int> condition = buildBooleanOperand(operands.front());
      FailureOr<int> body = buildSequence(operands.back());
      if (failed(condition) || failed(body))
        return failure();
      return rThrough(*condition, *body);
    }
    FailureOr<int> left = buildSequence(operands.front());
    FailureOr<int> right = buildSequence(operands.back());
    if (failed(left) || failed(right))
      return failure();
    int anything = rStar(anyRegex);
    switch (kind) {
    case SVAssertionBinaryOperator::Or:
      return rOr(*left, *right);
    case SVAssertionBinaryOperator::Intersect:
      return rInter(*left, *right);
    case SVAssertionBinaryOperator::And:
      // F.3.4.2: the operands match together and end at the later end point.
      return rOr(rInter(rCat(*left, anything), *right),
                 rInter(*left, rCat(*right, anything)));
    case SVAssertionBinaryOperator::Within:
      return rInter(rCat(anything, rCat(*left, anything)), *right);
    default:
      return reject(binary, "property operator is not a sequence operator");
    }
  }
  if (auto first = dyn_cast<semantic::SVFirstMatchAssertionExprOp>(operation)) {
    if (first.getMatchItemCount() != 0)
      return reject(first, "property automaton has no sequence match items");
    FailureOr<int> nested = buildSequence(getChildren(first).front());
    if (failed(nested))
      return failure();
    return rFirst(*nested);
  }
  if (auto matched = dyn_cast<semantic::SVSequenceWithMatchExprOp>(operation)) {
    if (matched.getMatchItemCount() != 0 || matched.getHasRepetition())
      return reject(matched, "property automaton has no sequence match items");
    return buildSequence(getChildren(matched).front());
  }
  return reject(operation, "this sequence operator is not supported by the "
                           "property automaton");
}

FailureOr<int> Compiler::buildBooleanOperand(Operation *operation) {
  while (auto instance =
             dyn_cast<semantic::SVAssertionInstanceExpressionOp>(operation))
    operation = getChildren(instance).front();
  if (auto simple = dyn_cast<semantic::SVSimpleAssertionExprOp>(operation)) {
    SmallVector<Operation *> children = getChildren(simple);
    if (children.size() == 1 && !simple.getHasRepetition() &&
        !isa<semantic::SVAssertionInstanceExpressionOp>(children.front()))
      return atomOf(children.front());
  }
  return reject(operation, "this operand must be a Boolean expression");
}

FailureOr<int> Compiler::buildInstanceProperty(
    semantic::SVAssertionInstanceExpressionOp instance) {
  if (instance.getLocalVariableCount() != 0)
    return reject(instance, "property automaton has no local variables");
  StringRef path = instance.getReferencedPath();
  SmallVector<Operation *> children = getChildren(instance);
  ArrayRef<Operation *> arguments =
      children.empty() ? ArrayRef<Operation *>{}
                       : ArrayRef<Operation *>(children).drop_front();
  // 16.12.17: a recursive instance is the state its enclosing instance is in.
  for (ActiveInstance &active : activeInstances) {
    if (active.path != path)
      continue;
    bool expanded = instance.getHasExpandedBody();
    size_t count = static_cast<size_t>(instance.getArgumentCount());
    if (expanded && (count != active.arguments.size() ||
                     !llvm::all_of_zip(arguments.take_front(count),
                                       active.arguments, sameExpression)))
      return reject(instance, "a recursive property instance that changes its "
                              "arguments has no finite automaton");
    active.recursive = true;
    return intern({FK::Call, active.call});
  }
  if (!instance.getHasExpandedBody() || children.empty())
    return reject(instance, "property instance has no expanded body");
  int call = callBodies.size();
  callBodies.push_back(fail);
  activeInstances.push_back(
      {path,
       SmallVector<Operation *>(
           arguments.take_front(static_cast<size_t>(instance.getArgumentCount()))),
       call});
  FailureOr<int> body = buildProperty(children.front());
  bool recursive = activeInstances.back().recursive;
  activeInstances.pop_back();
  if (failed(body))
    return failure();
  // Only a recursive instance needs a name. The others are their body
  // (F.4.1), whose result may be known before its first letter.
  if (!recursive)
    return *body;
  callBodies[call] = *body;
  return intern({FK::Call, call});
}

FailureOr<int>
Compiler::buildTemporalUnary(semantic::SVUnaryAssertionExprOp unary) {
  FailureOr<int> operand = buildProperty(getChildren(unary).front());
  if (failed(operand))
    return failure();
  SVAssertionUnaryOperator kind = unary.getOperatorKind();
  bool hasRange = unary.getHasRange();
  int64_t minimum = hasRange ? unary.getRangeMin().value_or(0) : 0;
  bool unbounded = !hasRange || unary.getRangeIsUnbounded();
  int64_t maximum = unbounded ? minimum : unary.getRangeMax().value_or(minimum);
  if (minimum > kMaxExpansion || maximum > kMaxExpansion)
    return rejectSize(unary, "a range of more than " + Twine(kMaxExpansion) +
                                 " ticks in this property is not supported");
  auto delayed = [&](int formula, int64_t count, bool strong) {
    for (int64_t index = 0; index != count; ++index)
      formula = fNext(formula, strong);
    return formula;
  };
  switch (kind) {
  case SVAssertionUnaryOperator::Not:
    return fNot(*operand);
  case SVAssertionUnaryOperator::NextTime:
  case SVAssertionUnaryOperator::SNextTime:
    // nexttime [n]: the operand at the nth tick; no range means one.
    return delayed(*operand, hasRange ? minimum : 1,
                   kind == SVAssertionUnaryOperator::SNextTime);
  case SVAssertionUnaryOperator::Always:
  case SVAssertionUnaryOperator::SAlways: {
    bool strong = kind == SVAssertionUnaryOperator::SAlways;
    if (unbounded)
      return delayed(fAlways(*operand), minimum, strong);
    int formula = *operand;
    for (int64_t index = minimum; index != maximum; ++index)
      formula = fChain({LinkAnd, *operand}, fNext(formula, strong));
    return delayed(formula, minimum, strong);
  }
  case SVAssertionUnaryOperator::Eventually:
  case SVAssertionUnaryOperator::SEventually: {
    bool strong = kind == SVAssertionUnaryOperator::SEventually;
    if (unbounded)
      return delayed(fEventually(*operand), minimum, strong);
    int formula = *operand;
    for (int64_t index = minimum; index != maximum; ++index)
      formula = fChain({LinkOr, *operand}, fNext(formula, strong));
    return delayed(formula, minimum, strong);
  }
  }
  return reject(unary, "unknown property operator");
}

FailureOr<int> Compiler::buildProperty(Operation *operation) {
  auto sequenceProperty = [&](Operation *sequenceExpr,
                              bool strong) -> FailureOr<int> {
    FailureOr<int> sequence = buildSequence(sequenceExpr);
    if (failed(sequence))
      return failure();
    // IEEE 1800-2023 16.12.2 (LRM 28848–28851) forbids empty matches for
    // sequences used as properties, independently of their other matches.
    if (nullable(*sequence))
      return reject(sequenceExpr,
                    "a sequence used as a property cannot admit an empty match");
    return fSequence(*sequence, strong);
  };
  if (!isProperty(operation))
    return sequenceProperty(operation, strongSequences);
  if (auto instance =
          dyn_cast<semantic::SVAssertionInstanceExpressionOp>(operation))
    return buildInstanceProperty(instance);
  if (auto simple = dyn_cast<semantic::SVSimpleAssertionExprOp>(operation))
    return buildProperty(getChildren(simple).front());
  if (auto clocking = dyn_cast<semantic::SVClockingAssertionExprOp>(operation)) {
    SmallVector<Operation *> children = getChildren(clocking);
    if (!sameClock(children.front()))
      return reject(clocking,
                    "property automaton requires one clock for the property");
    return buildProperty(children.back());
  }
  // The assertion's own monitor applies the outermost disable iff, the only one
  // a property can have (16.12).
  if (auto disabled = dyn_cast<semantic::SVDisableIffAssertionExprOp>(operation))
    return buildProperty(getChildren(disabled).back());
  if (auto strong = dyn_cast<semantic::SVStrongWeakAssertionExprOp>(operation))
    return sequenceProperty(getChildren(strong).front(),
                            strong.getStrength() ==
                                semantic::SVAssertionStrength::Strong);
  if (auto unary = dyn_cast<semantic::SVUnaryAssertionExprOp>(operation))
    return buildTemporalUnary(unary);
  if (auto conditional =
          dyn_cast<semantic::SVConditionalAssertionExprOp>(operation)) {
    SmallVector<Operation *> children = getChildren(conditional);
    FailureOr<int> condition = atomOf(children.front());
    FailureOr<int> whenTrue = buildProperty(children[1]);
    FailureOr<int> whenFalse =
        conditional.getHasElse() ? buildProperty(children[2])
                                 : FailureOr<int>(vacuous);
    if (failed(whenTrue) || failed(whenFalse))
      return failure();
    return fIf(*condition, *whenTrue, *whenFalse);
  }
  if (auto abort = dyn_cast<semantic::SVAbortAssertionExprOp>(operation)) {
    SmallVector<Operation *> children = getChildren(abort);
    FailureOr<int> operand = buildProperty(children.back());
    if (failed(operand))
      return failure();
    int atom = atomOf(children.front());
    if (!abort.getIsSynchronous() && !llvm::is_contained(asyncAtoms, atom))
      asyncAtoms.push_back(atom);
    int flags =
        (abort.getAction() == semantic::SVAssertionAbortAction::Accept ? 1
                                                                       : 0) |
        (abort.getIsSynchronous() ? 0 : 2);
    // The condition can hold at the first letter, which makes the result of any
    // operand vacuous (16.14.8 ab to ae).
    if (reportVacuity && (*operand == pass || *operand == fail))
      return intern({FK::Abort, atom, *operand, flags});
    return fAbort(atom, *operand, flags);
  }
  if (auto binary = dyn_cast<semantic::SVBinaryAssertionExprOp>(operation)) {
    SmallVector<Operation *> operands = getChildren(binary);
    if (operands.size() != 2)
      return reject(binary, "malformed binary property");
    SVAssertionBinaryOperator kind = binary.getOperatorKind();
    switch (kind) {
    case SVAssertionBinaryOperator::OverlappedImplication:
    case SVAssertionBinaryOperator::NonOverlappedImplication:
    case SVAssertionBinaryOperator::OverlappedFollowedBy:
    case SVAssertionBinaryOperator::NonOverlappedFollowedBy: {
      FailureOr<int> antecedent = buildSequence(operands.front());
      FailureOr<int> consequent = buildProperty(operands.back());
      if (failed(antecedent) || failed(consequent))
        return failure();
      // F.3.4.3.3: R |=> P is (R ##1 1) |-> P, and the followed-by operators
      // are the duals of the implications.
      bool nonoverlapped =
          kind == SVAssertionBinaryOperator::NonOverlappedImplication ||
          kind == SVAssertionBinaryOperator::NonOverlappedFollowedBy;
      int regex = nonoverlapped ? rCat(*antecedent, anyRegex) : *antecedent;
      if (kind == SVAssertionBinaryOperator::OverlappedImplication ||
          kind == SVAssertionBinaryOperator::NonOverlappedImplication)
        return fTrigger(regex, *consequent);
      return fNot(fTrigger(regex, fNot(*consequent)));
    }
    default:
      break;
    }
    FailureOr<int> left = buildProperty(operands.front());
    FailureOr<int> right = buildProperty(operands.back());
    if (failed(left) || failed(right))
      return failure();
    switch (kind) {
    case SVAssertionBinaryOperator::And:
      return fAnd({*left, *right});
    case SVAssertionBinaryOperator::Or:
      return fOr({*left, *right});
    case SVAssertionBinaryOperator::Implies:
      return fImplies(*left, *right);
    case SVAssertionBinaryOperator::Iff:
      return fIff(*left, *right);
    case SVAssertionBinaryOperator::Until:
      return fUntil(*left, *right, 0);
    case SVAssertionBinaryOperator::SUntil:
      return fUntil(*left, *right, 1);
    case SVAssertionBinaryOperator::UntilWith:
      return fUntil(*left, *right, 2);
    case SVAssertionBinaryOperator::SUntilWith:
      return fUntil(*left, *right, 3);
    default:
      return reject(binary, "this operator is not a property operator");
    }
  }
  return reject(operation, "this property operator is not supported by the "
                           "property automaton");
}

/// Merge the states that no word tells apart, since the monitor keeps a counter
/// for each state. The decisions of a state are reduced and in the order of the
/// atoms, so two states have the same ones when their roots are the same node.
/// All states stay when this would take too long.
static void minimizeStates(PropertyAutomaton &automaton) {
  size_t count = automaton.states.size();
  SmallVector<int> classes(count);
  size_t numClasses = 0;
  size_t rounds = kMaxMergeWork / (automaton.nodes.size() + count + 1);
  for (; rounds != 0; --rounds) {
    // The first round tells no states apart, and each round refines the last.
    SmallVector<PropertyAutomaton::Node> nodes;
    std::map<std::tuple<int, int, int>, int> nodeIds;
    llvm::DenseMap<int, int> merged;
    auto rebuild = [&](auto &&self, int index) -> int {
      if (auto known = merged.find(index); known != merged.end())
        return known->second;
      PropertyAutomaton::Node node = automaton.nodes[index];
      if (node.atom < 0) {
        if (node.whenFalse >= 0)
          node.whenFalse = classes[node.whenFalse];
      } else {
        node.whenFalse = self(self, node.whenFalse);
        node.whenTrue = self(self, node.whenTrue);
        if (node.whenFalse == node.whenTrue)
          return merged[index] = node.whenFalse;
      }
      auto [found, inserted] = nodeIds.try_emplace(
          std::make_tuple(node.atom, node.whenFalse, node.whenTrue),
          nodes.size());
      if (inserted)
        nodes.push_back(node);
      return merged[index] = found->second;
    };
    std::map<std::tuple<int, int, int, int>, int> classIds;
    SmallVector<int> refined;
    SmallVector<PropertyAutomaton::State> states;
    for (auto [index, state] : llvm::enumerate(automaton.states)) {
      PropertyAutomaton::State next = state;
      next.root = rebuild(rebuild, state.root);
      if (state.abortRoot >= 0)
        next.abortRoot = rebuild(rebuild, state.abortRoot);
      auto [found, inserted] =
          classIds.try_emplace(std::make_tuple(classes[index], next.root,
                                               next.abortRoot, next.atEnd),
                               states.size());
      if (inserted)
        states.push_back(next);
      refined.push_back(found->second);
    }
    classes = std::move(refined);
    if (states.size() == numClasses) {
      automaton.nodes = std::move(nodes);
      automaton.states = std::move(states);
      return;
    }
    numClasses = states.size();
  }
}

FailureOr<PropertyAutomaton> Compiler::compile(Operation *property) {
  FailureOr<int> initial = buildProperty(property);
  if (failed(initial))
    return failure();
  auto rejectWork = [&] {
    return rejectSize(property, "this property is too large to execute, as its "
                                "states take too long to compute");
  };
  if (work == 0)
    return rejectWork();

  PropertyAutomaton result;
  std::map<std::tuple<int, int, int>, int> nodeIds;
  auto internNode = [&](int atom, int whenFalse, int whenTrue) {
    auto [found, inserted] = nodeIds.try_emplace(
        std::make_tuple(atom, whenFalse, whenTrue), result.nodes.size());
    if (inserted)
      result.nodes.push_back({atom, whenFalse, whenTrue});
    return found->second;
  };
  std::map<int, int> stateIds;
  std::vector<int> pending;
  auto targetOf = [&](int formula) {
    if (formula == pass)
      return PropertyAutomaton::kPass;
    if (formula == vacuous)
      return reportVacuity ? PropertyAutomaton::kVacuousPass
                           : PropertyAutomaton::kPass;
    if (isFalse(formula))
      return PropertyAutomaton::kFail;
    auto [found, inserted] = stateIds.try_emplace(formula, stateIds.size());
    if (inserted)
      pending.push_back(formula);
    return found->second;
  };
  // A property with a constant result decides each attempt on its first letter.
  if (int target = targetOf(*initial); target < 0)
    result.states.push_back({internNode(-1, target, 0), -1, target});

  result.asyncAtoms = asyncAtoms;

  size_t processed = 0;
  while (processed != pending.size()) {
    if (pending.size() > kMaxBuiltStates || result.nodes.size() > kMaxNodes ||
        work == 0)
      return rejectWork();
    int formula = pending[processed++];
    SmallVector<int> stateAtoms;
    llvm::DenseSet<int> seen, visited;
    collectAtoms(formula, seen, visited, stateAtoms);
    llvm::sort(stateAtoms);
    // A Boolean and its negation are one expression.
    size_t expressions = llvm::count_if(stateAtoms, [&](int atom) {
      int opposite = oppositeOf(atom);
      return opposite < 0 || opposite > atom || !seen.contains(opposite);
    });
    if (expressions > kMaxAtomsPerState)
      return rejectSize(property,
                        "this property is too large to execute, as one tick "
                        "can depend on " +
                            Twine(expressions) +
                            " Boolean expressions and the limit is " +
                            Twine(kMaxAtomsPerState));
    auto buildDecisions =
        [&](ArrayRef<int> inputs,
            llvm::function_ref<int(const Valuation &)> transition) {
          Valuation letter(atoms.size(), false);
          auto expand = [&](auto &&self, size_t depth) -> int {
            if (work == 0 || result.nodes.size() > kMaxNodes)
              return 0;
            if (depth == inputs.size())
              return internNode(-1, targetOf(transition(letter)), 0);
            int atom = inputs[depth];
            letter[atom] = false;
            // No letter has a Boolean and its negation true.
            if (int opposite = oppositeOf(atom);
                opposite >= 0 && letter[opposite])
              return self(self, depth + 1);
            int whenFalse = self(self, depth + 1);
            letter[atom] = true;
            int whenTrue = self(self, depth + 1);
            return whenFalse == whenTrue
                       ? whenFalse
                       : internNode(atom, whenFalse, whenTrue);
          };
          return expand(expand, 0);
        };
    int root = buildDecisions(stateAtoms, [&](const Valuation &letter) {
      return settle(step(formula, letter));
    });
    SmallVector<int> activeAborts;
    seen.clear();
    collectActiveAbortAtoms(formula, seen, activeAborts);
    llvm::sort(activeAborts);
    int abortRoot = -1;
    if (!activeAborts.empty())
      abortRoot = buildDecisions(activeAborts, [&](const Valuation &letter) {
        return settle(fire(formula, letter));
      });
    result.states.push_back({root, abortRoot, targetOf(decideAtEnd(formula))});
    if (invalid)
      return failure();
  }
  if (work == 0 || result.nodes.size() > kMaxNodes)
    return rejectWork();
  result.atoms = atoms;
  result.negatedAtoms = negatedAtoms;
  minimizeStates(result);
  if (result.states.size() > kMaxStates)
    return rejectSize(property, "this property is too large to execute, as it "
                                "needs " +
                                    Twine(result.states.size()) +
                                    " states and the limit is " +
                                    Twine(kMaxStates));
  return result;
}

} // namespace

bool hasImpossibleSequence(Operation *property) {
  return property
      ->walk([](semantic::SVBinaryAssertionExprOp binary) {
        SVAssertionBinaryOperator kind = binary.getOperatorKind();
        bool impossible =
            (kind == SVAssertionBinaryOperator::Intersect ||
             kind == SVAssertionBinaryOperator::Within) &&
            Compiler(/*strongSequences=*/false, PropertyVacuity::Ignore,
                     [](Operation *) { return true; })
                .isImpossible(binary);
        return impossible ? WalkResult::interrupt() : WalkResult::advance();
      })
      .wasInterrupted();
}

FailureOr<PropertyAutomaton> compilePropertyAutomaton(
    Operation *property, bool strongSequences, PropertyVacuity vacuity,
    llvm::function_ref<bool(Operation *)> sameClock, bool &tooLarge) {
  Compiler compiler(strongSequences, vacuity, sameClock);
  FailureOr<PropertyAutomaton> automaton = compiler.compile(property);
  tooLarge = compiler.isTooLarge();
  return automaton;
}

} // namespace talos::simlowering
