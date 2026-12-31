//===- RandomProgramSMT.h - Random constraints as MLIR SMT ----*- C++ -*-===//

#ifndef TALOS_LIB_SOLVER_RANDOMPROGRAMSMT_H
#define TALOS_LIB_SOLVER_RANDOMPROGRAMSMT_H

#include "mlir/Dialect/SMT/IR/SMTOps.h"
#include "mlir/IR/BuiltinOps.h"

#include "llvm/ADT/ArrayRef.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace talos::solver {

struct SMTVariable {
  uint32_t offset;
  unsigned width;
  mlir::Value bits;
};

struct SMTVariableEquality {
  SMTVariable lhs;
  SMTVariable rhs;
};

enum class SMTCaptureBoundKind {
  LowerInclusive,
  LowerExclusive,
  UpperInclusive,
  UpperExclusive,
};

struct SMTVariableCaptureBound {
  SMTVariable target;
  uint32_t captureIndex;
  SMTCaptureBoundKind kind;
  bool isSigned;
  mlir::Value predicate;
};

struct SMTVariableDefinition {
  SMTVariable target;
  mlir::Value expression;
  uint32_t expressionBegin;
  uint32_t expressionEnd;
  std::vector<SMTVariable> dependencies{};
};

struct SMTHardConstraint {
  mlir::Value expression;
  std::vector<SMTVariable> dependencies;
  bool hasCapture = false;
  /// The constraint blocks whose mode decides whether this constraint holds:
  /// its own block, and each block whose mode its expression reads.
  uint64_t blocks = 0;
  /// The domain group that this constraint states, if it states one.
  std::optional<uint32_t> domainGroup = std::nullopt;
};

struct SMTSoftConstraint {
  mlir::Value expression;
  unsigned priority;
  std::vector<SMTVariable> dependencies;
  bool hasCapture = false;
  std::optional<SMTVariableEquality> directEquality;
  std::optional<SMTVariableDefinition> directDefinition;
  std::optional<SMTVariableCaptureBound> directCaptureBound;
};

/// An exact semantic-domain predicate carried by the runtime program. These
/// predicates are part of the hard formula, but are also retained separately
/// so compile-time proposal analysis can reproduce the compiler-emitted finite
/// domain instead of approximating it with one enclosing interval.
struct SMTFiniteDomain {
  SMTVariable target;
  mlir::Value predicate;
};

/// Owns a temporary, verified SMT-dialect module. The context must outlive the
/// module and all values retained from it, hence the declaration order.
struct RandomProgramSMT {
  std::unique_ptr<mlir::MLIRContext> context;
  mlir::OwningOpRef<mlir::ModuleOp> module;
  mlir::smt::SolverOp solver;
  mlir::Value assignment;
  std::vector<mlir::Value> captures;
  mlir::Value hard;
  std::vector<SMTVariable> variables;
  std::vector<SMTHardConstraint> hardConstraints;
  std::vector<SMTSoftConstraint> softConstraints;
  std::vector<SMTFiniteDomain> finiteDomains;
  std::vector<SMTVariableCaptureBound> directCaptureBounds;
  std::vector<SMTVariableEquality> directEqualities;
  std::vector<SMTVariableDefinition> directDefinitions;
  /// Predicates that must be unsatisfiable independently of the hard formula
  /// before overlapping semantic-domain records can be ruled out.
  std::vector<mlir::Value> domainOverlaps;
  /// Linear budget for optional dependency and component-table metadata.
  /// Exhaustion leaves the complete compiled Boolean sampler available.
  uint64_t proposalWorkLimit = 0;
};

std::optional<RandomProgramSMT> buildRandomProgramSMT(const uint8_t *program,
                                                      size_t programSize);

} // namespace talos::solver

#endif
