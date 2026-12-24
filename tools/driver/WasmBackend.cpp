//===- WasmBackend.cpp - wasm32 object and module emission ===//
//
// Implements TargetBackend for wasm32 using the shared compiler pipeline.
// Target initialization, features, sysroot discovery, and wasm-ld linking are
// handled here. wasm32 keeps generated modules compatible with browsers that
// do not support Memory64.
//
//===----------------------------------------------------------------------===//

#include "WasmBackend.h"

#include "BackendUtils.h"

#include "lld/Common/Driver.h"

#include "llvm/ADT/SmallString.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/MC/TargetRegistry.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/Process.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/Target/TargetMachine.h"
#include "llvm/Target/TargetOptions.h"

#include <memory>
#include <optional>
#include <system_error>

using namespace llvm;
using namespace mlir;

LLD_HAS_DRIVER(wasm)

extern "C" void LLVMInitializeWebAssemblyTargetInfo();
extern "C" void LLVMInitializeWebAssemblyTarget();
extern "C" void LLVMInitializeWebAssemblyTargetMC();
extern "C" void LLVMInitializeWebAssemblyAsmPrinter();

namespace talos::driver {
namespace {

constexpr StringLiteral kTargetTriple = "wasm32-unknown-emscripten";

// Emscripten's own runtime is built with shared memory, and wasm-ld rejects
// objects that lack these features against such a link. They are inert in a
// single-threaded module, and the staged runtime archive is compiled with the
// matching -matomics -mbulk-memory in cmake/TargetWasmSupport.cmake.
constexpr StringLiteral kTargetFeatures =
    "+atomics,+bulk-memory,+mutable-globals,+sign-ext";

/// Locates the sysroot holding wasm libc, libc++ and the startup object.
/// Search order: explicit --sysroot, EM_SYSROOT, then EMSDK's cached sysroot.
FailureOr<SmallString<256>> findWasmSysroot(StringRef explicitSysroot) {
  SmallString<256> sysroot;
  if (!explicitSysroot.empty()) {
    sysroot = explicitSysroot;
  } else if (std::optional<std::string> emsdk =
                 sys::Process::GetEnv("EM_SYSROOT")) {
    sysroot = *emsdk;
  } else if (std::optional<std::string> emsdk = sys::Process::GetEnv("EMSDK")) {
    sysroot = *emsdk;
    sys::path::append(sysroot, "upstream", "emscripten", "cache", "sysroot");
  } else {
    errs() << "talos: error: no wasm sysroot; pass --sysroot=<dir> or set "
              "EMSDK\n";
    return failure();
  }
  if (sys::fs::make_absolute(sysroot)) {
    errs() << "talos: error: invalid wasm sysroot '" << sysroot << "'\n";
    return failure();
  }
  sys::path::remove_dots(sysroot, true);
  if (!sys::fs::is_directory(sysroot)) {
    errs() << "talos: error: wasm sysroot '" << sysroot
           << "' is not a directory\n";
    return failure();
  }
  return sysroot;
}

LogicalResult linkWasmModule(StringRef modulePath, StringRef outputPath,
                             StringRef supportRoot,
                             const NativeOutputOptions &options) {
  if (!options.sharedLibraryInputs.empty()) {
    errs() << "talos: error: shared libraries are not linkable into a wasm "
              "module; link them statically instead\n";
    return failure();
  }

  FailureOr<SmallString<256>> sysroot =
      findWasmSysroot(options.explicitSysroot);
  if (failed(sysroot))
    return failure();

  SmallString<256> libraryDirectory(*sysroot);
  sys::path::append(libraryDirectory, "lib", "wasm32-emscripten");
  if (!sys::fs::is_directory(libraryDirectory)) {
    errs() << "talos: error: wasm sysroot '" << *sysroot
           << "' has no wasm32-emscripten libraries; a wasm64 sysroot cannot "
              "satisfy the 32-bit runtime ABI\n";
    return failure();
  }

  SmallString<256> runtimeArchive(supportRoot);
  sys::path::append(runtimeArchive, "libtalos_rt.a");
  if (!sys::fs::exists(runtimeArchive)) {
    errs() << "talos: error: wasm support is missing '" << runtimeArchive
           << "'\n";
    return failure();
  }

  for (StringRef filename :
       {"libstubs.a", "libnoexit.a", "libc.a", "libdlmalloc.a",
        "libcompiler_rt.a", "libc++.a", "libc++abi.a", "libunwind.a"}) {
    SmallString<256> path(libraryDirectory);
    sys::path::append(path, filename);
    if (!sys::fs::exists(path)) {
      errs() << "talos: error: wasm sysroot is missing '" << path << "'\n";
      return failure();
    }
  }

  FailureOr<SmallString<256>> temporary =
      makeTemporaryBeside(outputPath, ".wasm");
  if (failed(temporary)) {
    errs() << "talos: error: could not create temporary module beside '"
           << outputPath << "'\n";
    return failure();
  }
  sys::fs::remove(*temporary);

  SmallVector<std::string> owned;
  owned.push_back("wasm-ld");
  owned.push_back("--gc-sections");
  owned.push_back("--no-entry");
  owned.push_back("-mllvm");
  owned.push_back(("-" + kNoSelectToBranchOption).str());
  owned.push_back("--export=main");
  // The browser host invokes this no-entry module directly rather than
  // through a C runtime start routine. Export the allocator so it can marshal
  // the caller's UTF-8 argv into module-owned memory before calling main.
  owned.push_back("--export=malloc");
  owned.push_back("--export=free");
  // The host reads the design's final simulation time after main returns.
  // Both accessors are optional to a host, but wasm-ld drops anything not
  // reachable from an explicit export.
  owned.push_back("--export=talos_final_time");
  owned.push_back("--export=talos_time_precision_fs");
  if (options.vpi != "off")
    owned.push_back("--export=talos_rt_v1_vpi_object_model");
  owned.push_back("--export-memory");
  owned.push_back("--allow-undefined");
  owned.push_back("-o");
  owned.push_back(temporary->str().str());
  owned.push_back(modulePath.str());
  for (const NativeLinkInput &linkInput : options.nativeLinkInputs)
    owned.push_back(linkInput.path);
  owned.push_back(runtimeArchive.str().str());
  owned.push_back((Twine("-L") + libraryDirectory).str());
  // wasm-ld rescans archives to resolve cyclic static-library references.
  // These stable names are aliases for the ABI-suffixed archives selected by
  // Emscripten for wasm exceptions.
  for (StringRef library : {"-lstubs", "-lnoexit", "-lc", "-ldlmalloc",
                            "-lcompiler_rt", "-lc++", "-lc++abi", "-lunwind"})
    owned.push_back(library.str());

  SmallVector<const char *> arguments;
  for (std::string &argument : owned)
    arguments.push_back(argument.c_str());

  std::string stdoutText;
  std::string stderrText;
  raw_string_ostream stdoutStream(stdoutText);
  raw_string_ostream stderrStream(stderrText);
  lld::Result result = lld::lldMain(arguments, stdoutStream, stderrStream,
                                    {{lld::Wasm, &lld::wasm::link}});
  stdoutStream.flush();
  stderrStream.flush();
  if (!stdoutText.empty())
    outs() << stdoutText;
  if (result.retCode != 0) {
    errs() << stderrText;
    sys::fs::remove(*temporary);
    return failure();
  }
  if (!stderrText.empty())
    errs() << stderrText;
  if (failed(atomicallyReplace(*temporary, outputPath))) {
    sys::fs::remove(*temporary);
    return failure();
  }
  return success();
}

/// The wasm32 target.
class WasmBackend final : public TargetBackend {
public:
  StringRef getTriple() const override { return kTargetTriple; }
  StringRef getDescription() const override { return "wasm32"; }

  // The web toolchain ships an optimized wasm-object runtime. Emitting the
  // generated design as an object as well avoids rerunning Full LTO inside the
  // single-threaded browser compiler; optimizeLLVMModule and target codegen
  // have already honored the requested optimization level.
  bool usesFullLTO(uint32_t) const override { return false; }

  std::unique_ptr<TargetMachine>
  createTargetMachine(std::string &error, uint32_t optLevel) override {
    static bool initialized = false;
    if (!initialized) {
      LLVMInitializeWebAssemblyTargetInfo();
      LLVMInitializeWebAssemblyTarget();
      LLVMInitializeWebAssemblyTargetMC();
      LLVMInitializeWebAssemblyAsmPrinter();
      initialized = true;
    }
    Triple triple(kTargetTriple);
    const Target *target = TargetRegistry::lookupTarget(triple, error);
    if (!target)
      return nullptr;
    TargetOptions targetOptions;
    // WebAssembly has no PIC/code-model distinction to make; the defaults are
    // the only meaningful choice.
    return std::unique_ptr<TargetMachine>(target->createTargetMachine(
        triple, "generic", kTargetFeatures, targetOptions, std::nullopt,
        std::nullopt, getCodeGenOptLevel(optLevel)));
  }

  LogicalResult linkExecutable(ArrayRef<std::string> modulePaths,
                               StringRef outputPath, StringRef supportRoot,
                               const NativeOutputOptions &options,
                               bool thinLTO) override {
    if (thinLTO || modulePaths.size() != 1)
      return failure();
    return linkWasmModule(modulePaths.front(), outputPath, supportRoot,
                          options);
  }
};

} // namespace

std::unique_ptr<TargetBackend> createWasmBackend() {
  return std::make_unique<WasmBackend>();
}

} // namespace talos::driver
