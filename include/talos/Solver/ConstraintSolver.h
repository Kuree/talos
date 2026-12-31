//===- ConstraintSolver.h - Compiler-side constraint analysis -*- C++ -*-===//

#ifndef TALOS_SOLVER_CONSTRAINTSOLVER_H
#define TALOS_SOLVER_CONSTRAINTSOLVER_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "llvm/ADT/APInt.h"
#include "llvm/ADT/ArrayRef.h"

namespace talos::solver {

enum class Satisfiability { Unknown, Satisfiable, Unsatisfiable };

/// The cube of values satisfying (field & mask) == value. Both integers have
/// the same nonzero width and value has no bits outside mask.
struct RandomDomainPattern {
  llvm::APInt mask;
  llvm::APInt value;
};

/// Test whether any value matches two domain patterns, independently of user
/// constraints. Unsatisfiable proves that the cubes are disjoint. Equal-mask
/// patterns use radix ordering; mixed masks use one shared-prefix Z3 query.
/// Preparing that query is linear in the pattern words. Without compiler Z3, a
/// linear work budget can return Unknown instead of doing quadratic pair
/// comparisons.
Satisfiability
checkRandomDomainOverlap(llvm::ArrayRef<RandomDomainPattern> patterns,
                         uint64_t resourceLimit = 100000);

/// One literal in a propositional sum-of-products formula. Variables are
/// opaque caller-assigned identities; a negated literal represents !variable.
struct BooleanLiteral {
  uint32_t variable = 0;
  bool negated = false;

  bool operator==(const BooleanLiteral &other) const {
    return variable == other.variable && negated == other.negated;
  }
};

using BooleanCube = std::vector<BooleanLiteral>;

struct BooleanDNFAnalysis {
  /// An exactly equivalent deterministic DNF. Contradictory, duplicate, and
  /// subsumed cubes are removed even without Z3. The Z3 backend additionally
  /// proves globally redundant literals and cubes before generated runtime
  /// control flow is materialized.
  std::vector<BooleanCube> cubes;
  const char *backend = "heuristic";
  uint64_t solverQueries = 0;
};

/// Minimize a propositional DNF without exposing solver types to compiler
/// clients. Every accepted rewrite is equivalence-preserving; exhaustion of
/// the optional resource/query budgets merely returns a less-minimal formula.
BooleanDNFAnalysis minimizeBooleanDNF(std::vector<BooleanCube> cubes,
                                      uint64_t resourceLimit = 10000,
                                      uint64_t queryLimit = 4096);

/// An inclusive interval containing every value of one serialized random
/// variable that can participate in a hard-constraint solution. Signed
/// intervals use sign-bit-biased coordinates so ordinary unsigned interval
/// arithmetic preserves signed order. Variables are identified by their bit
/// range in the aggregate assignment.
struct RandomVariableDomain {
  uint32_t offset = 0;
  uint32_t width = 0;
  llvm::APInt lower = llvm::APInt(1, 0);
  llvm::APInt upper = llvm::APInt(1, 0);
  bool isSigned = false;
};

/// A Z3-verified bound whose value is read from a serialized runtime capture.
/// Generated proposals evaluate the capture once and sample the resulting
/// signed or unsigned interval without consulting a runtime solver. One lower
/// and one upper bound of the same signedness may form an intersected domain.
enum class RandomCaptureBoundKind {
  LowerInclusive,
  LowerExclusive,
  UpperInclusive,
  UpperExclusive,
};

struct RandomVariableCaptureBound {
  uint32_t offset = 0;
  uint32_t width = 0;
  uint32_t captureIndex = 0;
  RandomCaptureBoundKind kind = RandomCaptureBoundKind::UpperInclusive;
  bool isSigned = false;
};

/// A compile-time-proven equality between two serialized random variables.
/// Generated proposals sample `sourceOffset` and copy it to `targetOffset`.
struct RandomVariableAlias {
  uint32_t targetOffset = 0;
  uint32_t sourceOffset = 0;
  uint32_t width = 0;
};

/// A compile-time-proven assignment of one serialized random variable from a
/// contiguous RPN expression in the analyzed runtime program. Instruction
/// indices exclude the program header and `expressionEnd` is exclusive.
struct RandomVariableDefinition {
  uint32_t targetOffset = 0;
  uint32_t width = 0;
  uint32_t expressionBegin = 0;
  uint32_t expressionEnd = 0;
};

/// A complete table for one independent connected component of the hard
/// formula. Assignments use aggregate bit positions and have no bits outside
/// `mask`; variables outside the mask remain independently sampleable.
struct RandomAssignmentTable {
  llvm::APInt mask = llvm::APInt(1, 0);
  std::vector<llvm::APInt> assignments;
};

/// What no constraint_mode() or rand_mode() call can switch off (IEEE
/// 1800-2023 18.8, 18.9).
struct RandomFixedModes {
  /// Bit `i` is set when constraint block `i` is always enabled.
  uint64_t constraintBlocks = 0;
  /// Entry `i` is true when the variable of domain group `i` always takes a
  /// value of its domain.
  llvm::ArrayRef<bool> domainGroups;
};

struct RandomProgramAnalysis {
  Satisfiability satisfiability = Satisfiability::Unknown;
  const char *backend = "heuristic";
  /// A complete, deterministically ordered table of aggregate assignments
  /// satisfying the hard formula. Generated code is responsible for choosing
  /// an unbiased index for arbitrary table cardinalities.
  std::vector<llvm::APInt> assignmentTable;
  /// Complete tables for independent hard-constraint components. Components
  /// are deterministically ordered and their masks never overlap.
  std::vector<RandomAssignmentTable> assignmentTables;
  /// Aggregate masks for the syntactic connected components of the analyzed
  /// formula. Unconstrained variables are omitted and therefore form implicit
  /// singleton components. The partition is conservative: a component may
  /// contain independent variables, but random variables mentioned together
  /// by one effective constraint never appear in separate masks.
  std::vector<llvm::APInt> constraintComponentMasks;
  /// True when `constraintComponentMasks` is a complete dependency partition.
  /// A false value requires clients to conservatively assume that any random
  /// variables may be coupled.
  bool hasConstraintComponentPartition = false;
  std::vector<RandomVariableDomain> domains;
  std::vector<RandomVariableCaptureBound> captureBounds;
  std::vector<RandomVariableAlias> aliases;
  std::vector<RandomVariableDefinition> definitions;
  /// True when every soft priority was resolved into the analyzed formula.
  /// This is currently possible only when runtime captures cannot change the
  /// preferred satisfiable priority set.
  bool softPreferencesResolved = false;
  /// True only when either the global/component assignment tables or the
  /// domain, capture-bound, alias, and definition proposal (with full domains
  /// for omitted variables) is equivalent to the analyzed effective formula.
  bool proposalExact = false;
  /// True when the constraints that no mode can switch off are unsatisfiable
  /// by themselves. Set only when the fixed modes are given.
  bool unsatisfiableInEveryMode = false;
};

/// Analyze a versioned runtime random-constraint program. Dynamic captures
/// remain free bit-vector variables, so an Unsatisfiable result proves that no
/// runtime capture values can make the hard constraints satisfiable. When
/// `constantCaptures` supplies known compile-time bit-vector values for
/// individual capture slots, unsatisfiability analysis also checks whether the
/// hard constraints (and fixed-mode constraints) are unsatisfiable for those
/// fixed capture values. `captureDefinitions` is a second program whose hard
/// constraints relate the same capture slots to each other and to further slots
/// after them; the same analysis assumes them.
/// Capture-free soft constraints are resolved in priority order; when that is
/// possible, the effective formula below means the hard constraints plus the
/// selected satisfiable preferences. Reported variable domains conservatively
/// enclose the projection of all effective solutions, including every possible
/// runtime capture value. Capture bounds, aliases, and definitions are
/// relations implied by every effective solution. Assignment tables contain
/// every effective solution, either globally or independently per capture-free
/// connected component. Capture-dependent components remain on the
/// checker/runtime path unless a structural proposal covers them exactly. The
/// component-mask partition conservatively describes which random variables
/// can affect one another. Setting
/// `preferGlobalAssignmentTable` also attempts bounded global enumeration when
/// a structural proposal is already exact; clients that need the joint
/// conditional distribution, such as `solve before`, can request that stronger
/// result. Optional dependency and component-table metadata has a linear work
/// and output budget in the lowered constraint size, including bit widths.
/// Exhaustion can omit metadata or return Unknown; the complete compiled
/// Boolean sampler remains available. The API deliberately exposes no Z3 types.
RandomProgramAnalysis analyzeRandomProgram(
    const uint8_t *program, size_t programSize, uint64_t resourceLimit = 100000,
    bool preferGlobalAssignmentTable = false,
    const RandomFixedModes *fixedModes = nullptr,
    llvm::ArrayRef<std::optional<llvm::APInt>> constantCaptures = {},
    llvm::ArrayRef<uint8_t> captureDefinitions = {});

/// Compile the residual's exact arithmetic into a parameterized Boolean plan.
/// Z3 bit blasting preserves the explicitly named random/capture/mode inputs;
/// no solver or arithmetic interpreter is needed to specialize and sample it.
/// The returned bytes are appended to the unmodified residual, including a
/// trailer identifying its core byte count. A missing result diagnoses an
/// unsupported plan rather than silently reducing the sampling search space.
std::optional<std::vector<uint8_t>>
compileRandomSamplerPlan(const uint8_t *program, size_t programSize,
                         const std::vector<uint32_t> &captureWidths);

} // namespace talos::solver

#endif
