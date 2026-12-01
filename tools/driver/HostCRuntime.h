//===- HostCRuntime.h - Host C-runtime discovery --------------*- C++ -*-===//

#ifndef TALOS_TOOLS_DRIVER_HOSTCRUNTIME_H
#define TALOS_TOOLS_DRIVER_HOSTCRUNTIME_H

#include "mlir/Support/LogicalResult.h"

#include "llvm/ADT/StringRef.h"

#include <string>

namespace llvm::vfs {
class FileSystem;
}

namespace talos::driver {

/// ELF interpreter and development files for the host glibc ABI.
struct HostCRuntimeInputs {
  std::string dynamicLinker;
  std::string crt1;
  std::string crti;
  std::string crtn;
  std::string libc;
  std::string libm;
};

mlir::FailureOr<HostCRuntimeInputs> discoverHostCRuntime();
mlir::FailureOr<HostCRuntimeInputs>
findHostCRuntime(llvm::StringRef interpreter, llvm::StringRef multiarch,
                 llvm::StringRef libcPath, llvm::vfs::FileSystem &fs);

} // namespace talos::driver

#endif // TALOS_TOOLS_DRIVER_HOSTCRUNTIME_H
