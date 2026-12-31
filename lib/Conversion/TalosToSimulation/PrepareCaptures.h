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
  // Of the variables and interface members that a function called by an
  // always_comb or always_latch reads, those that only method calls of objects,
  // the constraints of their classes and actions of assertions read.
  llvm::DenseMap<mlir::Operation *, llvm::StringSet<>> methodReads;
  bool reads(mlir::Operation *unit, llvm::StringRef name) const {
    for (const auto *paths : {&readDescriptors, &virtualInterfaceReadMembers})
      if (auto found = paths->find(unit);
          found != paths->end() && found->second.contains(name))
        return true;
    return false;
  }
  // Read descriptors whose queues, dynamic or associative arrays some read may
  // look into: their contents change in place. Transitive through calls, like
  // readDescriptors.
  llvm::DenseMap<mlir::Operation *, llvm::StringSet<>> containerReadDescriptors;
  llvm::DenseMap<mlir::Operation *, llvm::StringSet<>> writtenDescriptors;
  // Units that write an object's properties, directly or in a call.
  llvm::DenseSet<mlir::Operation *> writesThroughHandle;
  // Written descriptors that some write names through a select, so that it
  // writes a part of them, those that some write is known to cover whole, and
  // those written with a nonblocking assignment. All are transitive through
  // calls, like writtenDescriptors.
  /// For a function that an always_comb or always_latch calls, the offset and
  /// width of each part of a variable or virtual interface member that it reads
  /// by a longest static prefix, with a width of UINT64_MAX for all of it.
  using ReadWindows = SensitivityReads;
  llvm::DenseMap<mlir::Operation *, llvm::StringMap<ReadWindows>> readWindows;
  llvm::DenseMap<mlir::Operation *, llvm::StringSet<>> partWrittenDescriptors;
  llvm::DenseMap<mlir::Operation *, llvm::StringSet<>> wholeWrittenDescriptors;
  llvm::DenseMap<mlir::Operation *, llvm::StringSet<>>
      nonblockingWrittenDescriptors;
  // The interface members a unit reads through a virtual interface handle,
  // writes there in a part not known here, writes whole, and writes with a
  // nonblocking assignment, each named by the interface and member as unit
  // lowering names it. Transitive through calls, like readDescriptors and
  // writtenDescriptors.
  llvm::DenseMap<mlir::Operation *, llvm::StringSet<>>
      virtualInterfaceReadMembers;
  llvm::DenseMap<mlir::Operation *, llvm::StringSet<>>
      virtualInterfacePartWrittenMembers;
  llvm::DenseMap<mlir::Operation *, llvm::StringSet<>>
      virtualInterfaceWholeWrittenMembers;
  llvm::DenseMap<mlir::Operation *, llvm::StringSet<>>
      virtualInterfaceNonblockingWrittenMembers;
  // The members that only some method of a virtual family may write, and that
  // the unit reads in no other way than through a method.
  llvm::DenseMap<mlir::Operation *, llvm::StringSet<>>
      virtualInterfaceMethodWrittenMembers;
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
  // The subroutines that only a call from C can run: those exported with DPI and
  // all that they call, without those that other code calls too (IEEE 1800-2023
  // 35.7).
  llvm::DenseSet<mlir::Operation *> exportOnlyCode;
  // For each code unit that writes an argument or return variable of a static
  // subroutine where other code can observe it, itself or in a function it
  // calls, one of these variables.
  llvm::DenseMap<mlir::Operation *, mlir::Operation *> observedVariables;
  // For each code unit that may publish scheduler state or run foreign code
  // through a subroutine call, one of those subroutines.
  llvm::DenseMap<mlir::Operation *, mlir::Operation *> publishingSubroutines;
  // Transitive code-unit summary of units that cannot run during net-delay
  // evaluation (triggers, overrides, process control, forks, or nonblocking
  // assignments), and one subroutine responsible when reached through a call.
  llvm::DenseSet<mlir::Operation *> mayNotRunInNetDelay;
  llvm::DenseMap<mlir::Operation *, mlir::Operation *>
      disallowedNetDelaySubroutines;
  // Transitive code-unit summary used where reentrant scheduler publication
  // is semantically observable, such as covergroup event-instant evaluation.
  // The value names a shared variable that the unit writes, when known.
  llvm::DenseMap<mlir::Operation *, llvm::StringRef> mayPublishSchedulerState;
  // Transitive summary of the units that pass an actual to a ref formal the
  // subroutine may write (IEEE 1800-2023 13.5.2).
  llvm::DenseSet<mlir::Operation *> passesWritableReference;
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

/// Analyze explicit unit captures and close descriptor captures over direct
/// calls and virtual method families. `design` holds the constraint templates
/// that randomize() calls name.
mlir::FailureOr<PreparedCaptures> analyzeCodeUnitCaptures(
    sim::SimDesignOp design, const PreparedUnits &units,
    const llvm::StringMap<DescriptorInfo> &descriptors,
    const llvm::StringMap<mlir::Operation *> &semanticSymbols,
    mlir::ArrayRef<ir::SVClassTypeOp> classSources,
    const DumpVarsCoverage &dumpCoverage, bool optimizePartialOutputs);

} // namespace talos::simlowering

#endif // TALOS_LIB_CONVERSION_TALOSTOSIMULATION_PREPARECAPTURES_H
