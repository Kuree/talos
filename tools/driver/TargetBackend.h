//===- TargetBackend.h - Code-generation target interface -------*- C++ -*-===//
//
// Everything from MLIR lowering through LLVM optimization and object writing
// is target-independent. What differs per target is which LLVM backend to
// initialize, the triple and target machine, where the staged link support
// lives, and how the executable is linked. That boundary is this class.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_TOOLS_DRIVER_TARGETBACKEND_H
#define TALOS_TOOLS_DRIVER_TARGETBACKEND_H

#include "mlir/Support/LogicalResult.h"
#include "talos/Analysis/NativeEvalRankAnalysis.h"

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/StringRef.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace llvm {
class TargetMachine;
}

namespace mlir {
class DialectRegistry;
class ModuleOp;
} // namespace mlir

namespace talos::driver {

/// Workaround for a bug in LLVM (seen in 22.1.6 to 23.1.6): CodeGenPrepare's
/// sinkSelectOperand moves a load past a write to the same memory. Check again
/// at each LLVM update: when stock LLVM is right,
/// test/LLVM/codegenprepare-select-load-bug.ll fails; then remove
///   - this option, disableSelectToBranch in TargetBackend.cpp and the uses of
///     both, one in each of the four backends;
///   - the notes in cmake/LLVMVersion.cmake and at -emit-llvm in Options.td;
///   - that test, and what only it needs: the feature aarch64-registered-target
///     in test/lit.cfg.py and config.llvm_targets in test/lit.site.cfg.py.in.
/// wide-load-before-write.sv and wide-load-thinlto.sv in test/Driver check
/// values and can stay, but their comments name that test and this option.
/// The runtime library is linked as bitcode with -flto: check it as well.
///
/// CodeGenPrepare turns a select with an expensive operand into a branch and
/// moves the operand into it. When the operand is a load and memory is written
/// between the load and the select, the load then reads the new value. Which
/// loads are expensive depends on the processor: on Cortex-X925 and several
/// Neoverse processors, integers of more than 128 bits and long vectors such as
/// <8 x i64>, but not on a generic AArch64 processor.
///
/// This option turns these branches off, for our own code generation and in
/// every link, as LLD compiles bitcode: with -flto the design and the runtime,
/// and always bitcode that the user names. To protect single loads is not
/// enough: a select that is an operand itself moves first and its load after
/// it, and the optimizer in a link rewrites what protects a load.
inline constexpr llvm::StringLiteral kNoSelectToBranchOption =
    "disable-cgp-select2branch";

enum class NativeOutputKind { Object, LLVMIR, Executable };

/// Which code-generation target the driver is producing.
enum class TargetKind {
  /// Host-native executable using the registered platform backend.
  Native,
  /// wasm32 modules for a WebAssembly host.
  Wasm,
};

struct SharedLibraryInput {
  // The canonical path is used for compiler-side loading and path
  // deduplication.  The supplied directory remains the runtime search
  // location so a symlinked input can be deployed without being rewritten.
  std::string canonicalPath;
  std::string suppliedDirectory;
  std::string basename;
  std::string loaderName;
  bool hasEmbeddedLoaderIdentity = false;
  bool hasVPIStartup = false;
  bool suppliedPathWasAbsolute = false;
  // Mach-O only: symbols the dylib binds from its host image at load time,
  // which the executable must export, or a flat namespace that may bind any.
  std::vector<std::string> hostImports;
  bool flatNamespace = false;
};

struct NativeLinkInput {
  enum class Kind { File, SharedLibrary };
  Kind kind = Kind::File;
  std::string path;
  size_t sharedLibraryIndex = 0;
};

class PassFailureRecord;

/// Writes the whole module before or after the first run of the pass with a
/// given argument, then exits, so that one slow pass of a large design can be
/// replayed with talos-opt. A path ending in ".mlirbc" receives bytecode;
/// any other path receives textual IR without locations.
struct PassIRDumpOptions {
  std::string before, after, path;
  bool enabled() const { return !before.empty() || !after.empty(); }
};

struct NativeOutputOptions {
  NativeOutputKind kind = NativeOutputKind::Executable;
  TargetKind target = TargetKind::Native;
  std::string outputPath;
  std::string explicitSysroot;
  std::string executablePath;
  std::vector<NativeLinkInput> nativeLinkInputs;
  std::vector<SharedLibraryInput> sharedLibraryInputs;
  std::string vpi = "off";
  std::string bytecodeScope = "required";
  std::string nativeScheduler = "auto";
  analysis::NativeRankStrategy nativeRank =
      analysis::NativeRankStrategy::Heuristic;
  std::string thinLTOCacheDir;
  bool bytecode = false;
  // Export the standardized sv* host API only for DPI-bearing designs. This
  // keeps the cold DPI archive members out of ordinary native executables.
  bool dpi = false;
  // Link the object runtime archive by default. Opting into LTO enables LLVM
  // whole-program optimization across generated native partitions.
  bool noLTO = true;
  bool timing = false;
  bool verifyEach = false;
  bool debugNativeExecutionCounts = false;
  PassIRDumpOptions irDump;
  /// Receives the name of a pass that fails, if set.
  PassFailureRecord *passFailure = nullptr;
  uint32_t optLevel = 3;
  uint32_t compileThreads = 1;
};

/// A code-generation target. Implementations own only the target-specific
/// pieces; the shared pipeline lives in TargetBackend.cpp.
class TargetBackend {
public:
  virtual ~TargetBackend() = default;

  /// Target triple for the LLVM module and the staged support directory.
  virtual llvm::StringRef getTriple() const = 0;

  /// Human-readable name used in diagnostics.
  virtual llvm::StringRef getDescription() const = 0;

  /// Initializes the LLVM backend on first use and builds a target machine.
  /// Returns null and sets `error` on failure.
  virtual std::unique_ptr<llvm::TargetMachine>
  createTargetMachine(std::string &error, uint32_t optLevel) = 0;

  /// Whether an executable link at this optimization level consumes bitcode
  /// and runs full LTO, rather than consuming a relocatable object.
  virtual bool usesFullLTO(uint32_t optLevel) const { return optLevel != 0; }

  /// Whether this backend can consume stable semantic compilation
  /// partitions. The default deliberately keeps targets such as wasm32 on
  /// their existing single-module path until their object/link semantics are
  /// implemented and validated independently.
  virtual bool supportsSemanticPartitions() const { return false; }

  /// Links a previously written module into an executable image. `modulePath`
  /// entries are bitcode for Full/Thin LTO and objects otherwise. Backends
  /// without partition support receive exactly one entry.
  virtual mlir::LogicalResult
  linkExecutable(llvm::ArrayRef<std::string> modulePaths,
                 llvm::StringRef outputPath, llvm::StringRef supportRoot,
                 const NativeOutputOptions &options, bool thinLTO) = 0;

  /// Locates the staged target-link support tree relative to the running
  /// driver, or nullopt when it is absent.
  std::optional<std::string>
  findSupportTree(llvm::StringRef executablePath) const;
};

/// Builds the backend for `target`, or null when this build does not include
/// it. A build configured for one target does not link the other's LLVM
/// backend or LLD driver, so availability is a build-time property.
std::unique_ptr<TargetBackend> createTargetBackend(TargetKind target);

/// Register the compile-time services this build's backends provide to the
/// compiler libraries. A native build validates a closed executable's embedded
/// design database with the runtime it links.
void registerTargetBackendServices(mlir::DialectRegistry &registry);

/// Make target layout available during semantic type normalization, before
/// references, bytecode descriptors and bit-stream plans acquire offsets.
mlir::LogicalResult configureTargetLayout(mlir::ModuleOp module,
                                          TargetKind target);

/// Compiles `module` all the way to the requested output.
mlir::LogicalResult emitTargetOutput(mlir::ModuleOp module,
                                     const NativeOutputOptions &options);

} // namespace talos::driver

#endif // TALOS_TOOLS_DRIVER_TARGETBACKEND_H
