//===- NativeRuntimeEntries.h - Native runtime entry catalog ----*- C++ -*-===//
//
// The native runtime entries generated code calls: each states its C symbol,
// its prototype and what native passes may assume about a call to it once, in
// NativeRuntimeEntries.def. Lowering declares entries from the catalog, and
// passes query the facts of a call's callee instead of keeping their own lists
// of entry names.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_DIALECT_NATIVE_NATIVERUNTIMEENTRIES_H
#define TALOS_DIALECT_NATIVE_NATIVERUNTIMEENTRIES_H

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/Support/LogicalResult.h"

#include <cstdint>
#include <optional>

namespace mlir {
class FlatSymbolRefAttr;
class Location;
class MLIRContext;
class ModuleOp;
class OpBuilder;
namespace LLVM {
class LLVMFuncOp;
class LLVMFunctionType;
} // namespace LLVM
} // namespace mlir

namespace talos {

enum class NativeRuntimeEntry : uint16_t {
#define TALOS_NATIVE_RUNTIME(Enum, symbol, signature, effects) Enum,
#include "talos/Dialect/Native/NativeRuntimeEntries.def"
};

/// The prefix the C symbols of the runtime library reserve.
inline constexpr llvm::StringLiteral kRuntimeSymbolPrefix = "talos_rt_";

namespace native_runtime {
/// A parameter or result type of an entry's prototype, as declared to LLVM:
/// the tokens of a row's SIG.
enum Type : uint8_t { V, I1, I8, I16, I32, I64, F32, F64, Ptr };

/// Facts about every call to an entry, whatever its arguments.
enum Effect : uint32_t {
  None = 0,
  /// Executes no actor, does not suspend and does not advance time: a
  /// generated eval activation keeps the call inline.
  EvalInline = 1u << 0,
  /// Cannot read, stage or consume a pending NBA capture.
  PendingTransparent = 1u << 1,
  /// Cannot read or change a ready set.
  ReadinessTransparent = 1u << 2,
  /// Cannot publish to a runtime actor between two NBA cuts of the eval
  /// coordinator.
  CutQuiet = 1u << 3,
  /// Cannot change the generic NBA queue's binding or add another writer
  /// between two of its captures.
  QueueStable = 1u << 4,
  /// Updates at most the generic NBA queue and its membership words, never
  /// which bitmap describes the queue.
  QueueCaptureOnly = 1u << 5,
  /// Declared cold: reached only from a cold path, such as a failed capacity
  /// test, or a diagnostic or termination service whose own cost dwarfs any
  /// code placement.
  Cold = 1u << 6,
  /// Observes the process that executes the call as a thread: process
  /// control and queries (IEEE 1800-2023 9.7), the blocks a disable can
  /// target (9.6.2), the processes it forks (9.3.2), and context DPI imports,
  /// which can reach any exported subroutine (35.5.3). See
  /// ThreadObservationAnalysis.
  ObservesThread = 1u << 7,
  /// Queues a deferred assertion report (16.4.1): a cold runtime exit of the
  /// activation, like $error, so the caller keeps its status channel.
  ReportsStatus = 1u << 8,
  /// Cannot latch a priority signal, fail the scheduler or an NBA queue, end
  /// the simulation, or disable or kill a process: the eval coordinator need
  /// not poll for a handoff after it.
  HandoffQuiet = 1u << 9,
};
} // namespace native_runtime

/// Whether `symbol` is in the namespace the runtime library reserves, whether
/// or not the catalog lists it.
inline bool isNativeRuntimeSymbol(llvm::StringRef symbol) {
  return symbol.starts_with(kRuntimeSymbolPrefix);
}

/// The entry `callee` names, if it is one.
std::optional<NativeRuntimeEntry> getNativeRuntimeEntry(llvm::StringRef callee);
/// The C symbol of `entry`.
constexpr llvm::StringLiteral getNativeRuntimeSymbol(NativeRuntimeEntry entry) {
  switch (entry) {
#define TALOS_NATIVE_RUNTIME(Enum, symbol, signature, effects)                 \
  case NativeRuntimeEntry::Enum:                                               \
    return #symbol;
#include "talos/Dialect/Native/NativeRuntimeEntries.def"
  }
  return "";
}
/// The facts of `entry`.
uint32_t getNativeRuntimeEffects(NativeRuntimeEntry entry);
/// Generated activations and their cold copies have no executing process.
/// A cold declaration by itself says nothing about this permission.
inline bool isEvalInline(NativeRuntimeEntry entry) {
  auto effects = getNativeRuntimeEffects(entry);
  return (effects &
          (native_runtime::EvalInline | native_runtime::ObservesThread)) ==
         native_runtime::EvalInline;
}
/// Whether every call to `callee` has `effect`; false for another callee.
bool hasNativeRuntimeEffect(llvm::StringRef callee,
                            native_runtime::Effect effect);
/// The result type of `entry`, then its parameter types.
llvm::ArrayRef<native_runtime::Type>
getNativeRuntimeSignature(NativeRuntimeEntry entry);
/// A reference to the symbol of `entry`, as a call's callee.
mlir::FlatSymbolRefAttr getNativeRuntimeCallee(mlir::MLIRContext *context,
                                               NativeRuntimeEntry entry);
/// The LLVM function type of `entry`.
mlir::LLVM::LLVMFunctionType
getNativeRuntimeFunctionType(mlir::MLIRContext *context,
                             NativeRuntimeEntry entry);
/// A new external declaration of `entry` at the insertion point of `builder`,
/// with the entry's prototype, its `native.runtime_entry` attribute and, for a
/// Cold entry, the `cold` attribute.
mlir::LLVM::LLVMFuncOp createNativeRuntimeDeclaration(mlir::OpBuilder &builder,
                                                      mlir::Location location,
                                                      NativeRuntimeEntry entry);
/// The declaration of `entry` in `module`: the existing one, or a new one
/// (createNativeRuntimeDeclaration) at the start of the module. An existing
/// declaration of another type or calling convention is reported as an error
/// on it; native lowering rejects such a module on entry
/// (verifyNativeRuntimeDeclarations), so only a lowering pass run on its own
/// reaches that report.
mlir::LLVM::LLVMFuncOp declareNativeRuntime(mlir::ModuleOp module,
                                            NativeRuntimeEntry entry);
/// Whether every function of `module` that a runtime entry names has the
/// entry's prototype and the C calling convention, whether or not anything
/// calls it: declareNativeRuntime reuses such a declaration. Reports each one
/// that does not.
llvm::LogicalResult verifyNativeRuntimeDeclarations(mlir::ModuleOp module);
/// Declares each of `entries` in order (declareNativeRuntime).
void declareNativeRuntimes(mlir::ModuleOp module,
                           llvm::ArrayRef<NativeRuntimeEntry> entries);

} // namespace talos

#endif
