//===- Frontend.h - Talos SystemVerilog frontend support ------*- C++ -*-===//

#ifndef TALOS_FRONTEND_FRONTEND_H
#define TALOS_FRONTEND_FRONTEND_H

#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/OwningOpRef.h"
#include "mlir/Support/LogicalResult.h"

#include "talos/Frontend/SDF.h"
#include "talos/Frontend/SourceTokens.h"

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/STLFunctionalExtras.h"
#include "llvm/ADT/StringSet.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace mlir {
class MLIRContext;
} // namespace mlir

namespace talos::frontend {

enum class MinTypMax : uint8_t {
  Min,
  Typ,
  Max,
};

enum class LibraryInputKind : uint8_t {
  File,
  Map,
};

struct LibraryInput {
  LibraryInputKind kind;
  std::string path;
};

/// Talos-owned, typed configuration for the slang driver. This is the public
/// frontend contract; no third-party driver option type crosses this boundary.
struct FrontendOptions {
  LanguageVersion languageVersion = LanguageVersion::IEEE1800_2023;
  MinTypMax minTypMax = MinTypMax::Typ;

  std::vector<std::string> includeDirs;
  std::vector<std::string> includeSystemDirs;
  std::vector<std::string> defines;
  std::vector<std::string> undefines;
  std::vector<std::string> libDirs;
  std::vector<std::string> libExts;
  std::vector<LibraryInput> libraryInputs;
  std::vector<std::string> topModules;
  std::vector<std::string> paramOverrides;
  std::vector<std::string> warningOptions;
  bool warningsAlreadyReported = false;
  std::vector<std::string> suppressWarningsPaths;
  std::vector<std::string> slangArgs;
  /// Holds standard input once the input '-' has read it, for another
  /// compilation of the same inputs. Standard input cannot be read twice.
  std::optional<std::string> *standardInputCache = nullptr;

  bool singleUnit = false;
  /// Provide the compiler-owned IEEE 1801 package and supply intrinsics.
  bool enableUPF = false;
  /// Import executable integral values in the two-state domain. Elaboration
  /// still uses the source language's types; X/Z data bits become zero when
  /// entering the executable model, whose uninitialized integral storage is
  /// zero. This is a semantic mode, not a speculative two-state optimization.
  bool twoState = false;
  bool librariesInheritMacros = false;
  bool allowUseBeforeDeclare = false;
  bool ignoreUnknownModules = false;
  std::optional<uint32_t> maxIncludeDepth;
  std::optional<uint32_t> errorLimit;
  std::optional<std::string> timeScale;
  std::optional<uint32_t> numThreads;
  bool collectCoverageSourceFiles = false;
  /// Retain source facts only needed for VPI reflection.
  bool collectVPIReflection = true;
  /// Bind each unknown system task call to a user-defined system task that a
  /// VPI startup routine registers when the simulator starts (IEEE 1800-2023
  /// 36.9.1).
  bool deferUserSystemTasks = false;
  SDFResourceLimits sdfLimits;
  /// The default pulse limits in percent of a module path delay (IEEE
  /// 1800-2023 30.7.2).
  unsigned pulseRejectPercent = 100, pulseErrorPercent = 100;
};

/// Run preprocessing without parsing or elaborating the resulting token
/// stream. The returned string is the fully preprocessed source text.
mlir::FailureOr<std::string>
preprocessSystemVerilog(llvm::ArrayRef<std::string> inputFilenames,
                        const FrontendOptions &options);

/// Lex the given files as written, without preprocessing, and list each token
/// and comment on its own line as "<byte offset> <byte length> <kind>", where
/// kind is slang's TokenKind or TriviaKind name. Whitespace is omitted. With
/// more than one file, each file's lines follow a "file <path>" line.
mlir::FailureOr<std::string>
listSystemVerilogTokens(llvm::ArrayRef<std::string> inputFilenames,
                        const FrontendOptions &options);

/// Import one SystemVerilog compilation from the given primary source files.
/// Frontend search paths, macros, libraries, and language settings are supplied
/// through `options`. The returned module has passed the MLIR verifier when
/// `verifyIR` is true. When supplied, `hasVPIReader` selects whether to collect
/// VPI reflection based on the C names of elaborated DPI imports.
mlir::FailureOr<mlir::OwningOpRef<mlir::ModuleOp>>
importSystemVerilog(llvm::ArrayRef<std::string> inputFilenames,
                    mlir::MLIRContext &context, const FrontendOptions &options,
                    bool verifyIR = true,
                    llvm::function_ref<bool(const llvm::StringSet<> &)>
                        hasVPIReader = {});

/// Return the version string from the upstream slang library in this build.
std::string getSlangVersion();

} // namespace talos::frontend

#endif // TALOS_FRONTEND_FRONTEND_H
