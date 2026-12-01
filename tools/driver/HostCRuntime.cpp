//===- HostCRuntime.cpp - Host C-runtime discovery -----------------------===//

#include "HostCRuntime.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallString.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/VirtualFileSystem.h"
#include "llvm/Support/raw_ostream.h"

#include <dlfcn.h>
#include <gnu/libc-version.h>

using namespace llvm;
using namespace mlir;

namespace talos::driver {

FailureOr<HostCRuntimeInputs> findHostCRuntime(StringRef interpreter,
                                               StringRef multiarch,
                                               StringRef libcPath,
                                               vfs::FileSystem &fs) {
  if (!sys::path::is_absolute(interpreter) || !fs.exists(interpreter)) {
    errs() << "talos: error: host dynamic linker is missing: " << interpreter
           << '\n';
    return failure();
  }

  SmallVector<std::string, 12> directories;
  auto addDirectory = [&](StringRef path) {
    if (sys::path::is_absolute(path) && !llvm::is_contained(directories, path))
      directories.push_back(path.str());
  };
  // glibc and its development files can be split between /lib and /usr/lib.
  auto addLibraryDirectory = [&](StringRef directory) {
    addDirectory(directory);
    if (directory.starts_with("/lib"))
      addDirectory(("/usr" + directory).str());
    else if (directory.starts_with("/usr/lib"))
      addDirectory(directory.drop_front(4));
  };
  if (!libcPath.empty())
    addLibraryDirectory(sys::path::parent_path(libcPath));
  if (!multiarch.empty())
    addLibraryDirectory(("/lib/" + multiarch).str());

  // The ABI interpreter may be a symlink into the distribution's library
  // directory, including an installation outside the conventional prefixes.
  SmallString<256> realInterpreter;
  if (!fs.getRealPath(interpreter, realInterpreter))
    addLibraryDirectory(sys::path::parent_path(realInterpreter));
  addLibraryDirectory(sys::path::parent_path(interpreter));
  if (sizeof(void *) == 8)
    addLibraryDirectory("/lib64");
  addLibraryDirectory("/lib");

  HostCRuntimeInputs result;
  result.dynamicLinker = interpreter.str();
  struct FileInput {
    StringRef name;
    std::string &path;
  };
  FileInput inputs[] = {{"Scrt1.o", result.crt1},
                        {"crti.o", result.crti},
                        {"crtn.o", result.crtn},
                        {"libc.so", result.libc},
                        {"libm.so", result.libm}};
  SmallVector<StringRef, 5> missing;
  for (FileInput input : inputs) {
    for (StringRef directory : directories) {
      SmallString<256> path(directory);
      sys::path::append(path, input.name);
      auto status = fs.status(path);
      if (status && status->isRegularFile()) {
        input.path = path.str().str();
        break;
      }
    }
    if (input.path.empty())
      missing.push_back(input.name);
  }
  if (missing.empty())
    return result;

  errs() << "talos: error: host C runtime is missing ";
  llvm::interleaveComma(missing, errs());
  errs() << "; install the host distribution's libc development files "
            "(common package names: libc6-dev, glibc-devel, or glibc; musl "
            "development files are not a glibc substitute)\nsearched:";
  for (StringRef path : directories)
    errs() << "\n  " << path;
  errs() << '\n';
  return failure();
}

FailureOr<HostCRuntimeInputs> discoverHostCRuntime() {
  // A native simulation uses the same glibc ABI as this process. Its loaded
  // libc location also works on hosts with a different layout from the builder.
  Dl_info info{};
  StringRef libcPath;
  if (dladdr(reinterpret_cast<const void *>(&gnu_get_libc_version), &info) &&
      info.dli_fname)
    libcPath = info.dli_fname;
  return findHostCRuntime(TALOS_ELF_INTERPRETER, TALOS_LIBC_MULTIARCH, libcPath,
                          *vfs::getRealFileSystem());
}

} // namespace talos::driver
