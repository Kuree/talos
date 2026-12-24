//===- NativeUnknownWrites.h - Where native code may write X/Z --*- C++ -*-===//
//
// A two-state copy reads the value plane alone of the state that a test found
// free of X and Z. One test may admit several bodies only while none of them
// may write X or Z to state that another one relies on: division by zero, an
// index out of range or a body in four states does so from known inputs (IEEE
// 1800-2023 11.4.3, 11.5.1). This query names those writes, in the physical
// bits that the tests name too, so that aliases of one place (collapsed ports,
// reference arguments, connected nets) compare equal.
//
//===----------------------------------------------------------------------===//
#ifndef TALOS_CONVERSION_SIMULATIONTOLLVM_NATIVE_UNKNOWN_WRITES_H
#define TALOS_CONVERSION_SIMULATIONTOLLVM_NATIVE_UNKNOWN_WRITES_H

#include "SimulationAOTPlanning.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/StringMap.h"

namespace talos::detail {

class NativeUnknownWrites {
public:
  /// The unknown-plane bits that code may set at once, before it returns.
  /// Nonblocking assignments take effect later, behind the test of their
  /// commit, and do not count.
  struct Writes {
    /// Some write has no bound: it may reach every bit.
    bool everywhere = false;
    /// Bits [first, second).
    llvm::SmallVector<std::pair<uint64_t, uint64_t>, 2> ranges;

    bool empty() const { return !everywhere && ranges.empty(); }
    void add(const Writes &other);
    bool meets(llvm::ArrayRef<NativePromotionRange> tested) const;
  };

  explicit NativeUnknownWrites(mlir::ModuleOp module);

  /// The writes of `function` and everything it calls. A name without a body
  /// may write everywhere.
  const Writes &of(llvm::StringRef function);

private:
  struct Local {
    Writes writes;
    llvm::SmallVector<llvm::StringRef, 2> callees;
  };
  const Local &getLocal(mlir::Operation *function);

  llvm::StringMap<mlir::Operation *> functions;
  llvm::DenseMap<mlir::Operation *, std::unique_ptr<Local>> locals;
  llvm::StringMap<std::unique_ptr<Writes>> closures;
  /// A client's callback may run and write where a transition is published.
  bool writableObservers = false;
};

} // namespace talos::detail

#endif
