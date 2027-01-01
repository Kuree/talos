//===- OrdinaryWrites.h - Caller-aware procedural power writes ----------===//

#ifndef TALOS_UPF_ORDINARYWRITES_H
#define TALOS_UPF_ORDINARYWRITES_H

#include "ClockSnapshot.h"
#include "Retention.h"
#include "llvm/ADT/DenseSet.h"
#include <functional>

namespace talos::upf_detail {
// Final physical ownership and exact published policy, after retention has
// split its normal/output state. Generated policy stores are not producers.
struct WriteDomain {
  std::string name;
  Descriptor epoch;
  llvm::DenseSet<uint64_t> ordinary, retained;
  llvm::DenseSet<mlir::Operation *> actors;
  llvm::SmallVector<Descriptor> dependencies;
  bool exact = false, immutable = false;
  std::function<mlir::Value(mlir::OpBuilder &, mlir::Location, mlir::Value)>
      normal;
};
struct OrdinaryWriteOptions {
  sim::SimDesignOp design;
  sim::SimFuncOp root;
  llvm::ArrayRef<sim::SimFuncOp> functions;
  const llvm::DenseSet<uint64_t> &originalStorage;
  llvm::ArrayRef<WriteDomain> domains;
  llvm::ArrayRef<RetentionWrite> retainedWrites;
  ClockSnapshots &clocks;
  std::function<Descriptor(mlir::Location, llvm::StringRef, mlir::Type)>
      storage;
  std::function<sim::SimFuncOp(mlir::Location, llvm::StringRef,
                               llvm::ArrayRef<mlir::Type>, sim::EntryKind)>
      function;
};

// Instrument original procedural statements once, retaining both the caller's
// execution provenance and the destination root's independent power policy.
mlir::LogicalResult lowerOrdinaryUPFWrites(const OrdinaryWriteOptions &options);
} // namespace talos::upf_detail
#endif
