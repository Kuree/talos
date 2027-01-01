//===- ClockSnapshot.h - Event-time qualification of pending actors -----===//
#ifndef TALOS_UPF_CLOCKSNAPSHOT_H
#define TALOS_UPF_CLOCKSNAPSHOT_H
#include "ControlValue.h"
#include <functional>
#include <memory>
namespace talos::upf_detail {
struct FrozenClock {
  Descriptor epoch, valid;
};
struct ClockSnapshotOptions {
  sim::SimFuncOp root;
  std::function<Descriptor(mlir::Location, llvm::StringRef, mlir::Type)>
      storage;
  std::function<sim::SimFuncOp(mlir::Location, llvm::StringRef,
                               llvm::ArrayRef<mlir::Type>, sim::EntryKind)>
      function;
};
// One history and arming bit per original event control, with independent
// domain and retention qualification channels. No activation body is sampled.
class ClockSnapshots {
public:
  explicit ClockSnapshots(ClockSnapshotOptions options);
  ~ClockSnapshots();
  mlir::FailureOr<FrozenClock>
  freeze(sim::SimFuncOp writer, llvm::StringRef name, Descriptor epoch,
         llvm::function_ref<mlir::Value(mlir::OpBuilder &, mlir::Location,
                                        mlir::Value)>
             eligible);
  mlir::LogicalResult finalize();

private:
  struct Impl;
  std::unique_ptr<Impl> impl;
};
mlir::Value clockEdge(mlir::OpBuilder &b, mlir::Location loc,
                      mlir::Value before, mlir::Value after,
                      sim::EdgeKind kind);
} // namespace talos::upf_detail
#endif
