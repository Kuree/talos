//===- PrepareCaptures.h - Code-unit capture analysis -----------*- C++ -*-===//

#ifndef TALOS_LIB_CONVERSION_TALOSTOSIMULATION_PREPARECAPTURES_H
#define TALOS_LIB_CONVERSION_TALOSTOSIMULATION_PREPARECAPTURES_H

#include "PrepareTopology.h"
#include "PrepareUnits.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"

namespace talos::simlowering {

struct PreparedLocal {
  std::string path;
  mlir::Type type;
  bool automatic = false;
  bool patternVariable = false;
  bool net = false;
  bool argumentRef = false;
  mlir::Operation *source = nullptr;
};

struct PreparedConstant {
  std::string path;
  sim::FrozenConstantAttr value;
};

/// Whether the property of an object that `property` names, or a part of it, is
/// the target of a write, including through a writable ref argument.
bool mayWriteProperty(mlir::Operation *property,
                      const llvm::DenseSet<mlir::Operation *> &writableActuals);

inline bool isContextResolvableStorage(const DescriptorInfo &descriptor) {
  return descriptor.kind == DescriptorInfo::Kind::Storage &&
         (!descriptor.rootType || descriptor.rootType == descriptor.type) &&
         descriptor.viewOffset == 0 && descriptor.viewIndices.empty() &&
         !descriptor.aggregateViewType && descriptor.packedViewOffset == 0;
}

struct PreparedCaptures {
  llvm::DenseMap<mlir::Operation *,
                 mlir::SmallVector<std::pair<std::string, DescriptorInfo>>>
      descriptors;
  llvm::DenseMap<mlir::Operation *, llvm::StringSet<>> readDescriptors;
  // Read descriptors whose queues, dynamic or associative arrays some read may
  // look into: their contents change in place. Transitive through calls, like
  // readDescriptors.
  llvm::DenseMap<mlir::Operation *, llvm::StringSet<>> containerReadDescriptors;
  llvm::DenseMap<mlir::Operation *, llvm::StringSet<>> writtenDescriptors;
  // Units that write an object's properties, directly or in a call.
  llvm::DenseSet<mlir::Operation *> writesThroughHandle;
  llvm::DenseMap<mlir::Operation *, llvm::StringSet<>>
      virtualInterfaceReadMembers;
  bool writesInterfaceMember = false;
  llvm::DenseMap<mlir::Operation *, mlir::SmallVector<PreparedLocal>> locals;
  llvm::DenseMap<mlir::Operation *, mlir::SmallVector<PreparedConstant>>
      constants;
  llvm::DenseMap<mlir::Operation *, mlir::SmallVector<PreparedLocal>>
      observerLocals;
  llvm::DenseMap<mlir::Operation *, mlir::SmallVector<PreparedLocal>>
      observerValues;
  llvm::DenseMap<mlir::Operation *, llvm::StringSet<>> observerReadLocals;
  llvm::DenseSet<mlir::Operation *> indirectRefTasks;
  llvm::DenseSet<mlir::Operation *> contextStorageSources;
  // The arguments of static subroutines that code outside of the subroutine
  // names, as in f.b, or a process or postponed display that the subroutine
  // starts, and the other arguments of these subroutines. The subroutine uses
  // their static variables (IEEE 1800-2023 6.21, 13.3.1, 13.4.2).
  llvm::DenseSet<mlir::Operation *> sharedFormals;
  // The other arguments of static functions that a call can read, or copy out
  // at its return, with the value that an earlier or nested call left in them
  // (IEEE 1800-2023 6.21, 13.4.2).
  llvm::DenseSet<mlir::Operation *> retainedFormals;
  // The static functions that contain a return statement with a value.
  llvm::DenseSet<mlir::Operation *> returnsValue;
  // A covergroup event cannot sample a function's saved result.
  llvm::DenseSet<mlir::Operation *> savedReturnReaders;
  // The subroutines that only a call from C can run: those exported with DPI and
  // all that they call, without those that other code calls too (IEEE 1800-2023
  // 35.7).
  llvm::DenseSet<mlir::Operation *> exportOnlyCode;
  // Preserve the operation and the subroutine that performs it across
  // calls, including virtual dispatch.
  struct NetDelayRestriction {
    mlir::Operation *source;
    llvm::StringRef action;
  };
  llvm::DenseMap<mlir::Operation *, NetDelayRestriction> netDelayRestrictions;
  // Transitive code-unit summary used where reentrant scheduler publication
  // is semantically observable, such as covergroup event-instant evaluation.
  // The value names a shared variable that the unit writes, when known.
  llvm::DenseMap<mlir::Operation *, llvm::StringRef> mayPublishSchedulerState;
  // Transitive summary of the units that pass an actual to a ref formal the
  // subroutine may write (IEEE 1800-2023 13.5.2).
  llvm::DenseSet<mlir::Operation *> passesWritableReference;
  // Combinational or latched blocks whose deferred (nonblocking or
  // fork...join_none) writes may overlap a watched input (9.2.2.2.1, 10.4.2,
  // 13.4.4).
  llvm::DenseSet<mlir::Operation *> ignoresOwnUpdates;
  // Combinational or latched blocks that call a task.
  llvm::DenseSet<mlir::Operation *> callsTask;
  // The names of the ref arguments and modport ports that can refer to 2-state
  // bits whose storage holds X or Z bits (IEEE 1800-2023 6.11.2, 7.3).
  mlir::SmallVector<std::string> unknownBitReferences;
  // Transitive code-unit summary of the units whose execution may run foreign
  // code that can call VPI: a context import (IEEE 1800-2023 35.5.3,
  // lrm-2023.txt:64300) or the calltf of a user-defined system task (36.8.3,
  // lrm-2023.txt:65055). A noncontext import touches only its actual
  // arguments (lrm-2023.txt:64297) and is not such code. A call this
  // analysis cannot resolve counts as foreign code.
  llvm::DenseSet<mlir::Operation *> mayRunForeignCode;
};

/// Slang flattens `vif.child.member` and `vif.child.method()` receivers to the
/// original virtual handle while retaining the nested selection in the exact
/// referenced symbol. Freeze that symbol ancestry for later unit isolation.
void freezeVirtualInterfaceReceiverMembers(
    mlir::Operation *expression, mlir::Operation *receiver,
    mlir::SymbolRefAttr reference,
    const llvm::StringMap<mlir::Operation *> &semanticSymbols,
    mlir::Builder &builder);

/// The interface that an access through a virtual interface handle selects
/// from and `member`, keyed as unit lowering keys them, or none for any other
/// expression or a nested interface instance.
std::optional<std::string>
getVirtualInterfaceKey(ir::SVMemberAccessExpressionOp access,
                       llvm::StringRef member);

/// The interface and the storage of the sampled value (getClockingSampleMember)
/// that a read of a clocking input through a virtual interface handle names,
/// or none for any other expression.
std::optional<std::string>
getVirtualInterfaceClockingSampleKey(mlir::Operation *operation);

using ClassFields = llvm::DenseMap<mlir::Operation *, mlir::FlatSymbolRefAttr>;
using RandomizeHooks = llvm::DenseMap<
    mlir::Operation *,
    mlir::SmallVector<mlir::SmallVector<mlir::SmallVector<mlir::Operation *>>>>;
/// The subroutines and initializers that each unit can run directly, also
/// where the source shows no call.
using CallEdges =
    llvm::DenseMap<mlir::Operation *, mlir::SmallVector<mlir::Operation *>>;
mlir::LogicalResult prepareWaitNames(
    sim::SimDesignOp design, const PreparedUnits &units,
    const llvm::StringMap<DescriptorInfo> &descriptors,
    const llvm::StringMap<mlir::Operation *> &symbols,
    const ClassFields &fields,
    mlir::ArrayRef<std::pair<mlir::Operation *, mlir::Operation *>> overrides,
    const RandomizeHooks &hooks, const CallEdges &callEdges,
    PreparedCaptures &captures);

/// Analyze explicit unit captures and close descriptor captures over direct
/// calls and virtual method families. `design` holds the constraint templates
/// that randomize() calls name.
mlir::FailureOr<PreparedCaptures> analyzeCodeUnitCaptures(
    sim::SimDesignOp design, const PreparedUnits &units,
    const llvm::StringMap<DescriptorInfo> &descriptors,
    const llvm::StringMap<mlir::Operation *> &semanticSymbols,
    mlir::ArrayRef<ir::SVClassTypeOp> classSources, const ClassFields &fields,
    bool optimizePartialOutputs, bool vpiCanObserve);

} // namespace talos::simlowering

#endif // TALOS_LIB_CONVERSION_TALOSTOSIMULATION_PREPARECAPTURES_H
