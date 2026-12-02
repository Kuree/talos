//===- ClassPath.h - Compiler paths for ambiguous class names ---*- C++ -*-===//

#ifndef TALOS_DIALECT_CLASSPATH_H
#define TALOS_DIALECT_CLASSPATH_H

#include "llvm/ADT/StringRef.h"

namespace talos {

// This private first segment disambiguates classes and their descendants in
// compiler maps. Design images use the authored spelling.
inline constexpr llvm::StringLiteral privateClassPathPrefix = "$class.";
inline constexpr llvm::StringLiteral classVPILocalNameAttr = "vpi_class_local_name";

inline llvm::StringRef authoredClassPath(llvm::StringRef path) {
  llvm::StringRef authored = path;
  if (authored.consume_front(privateClassPathPrefix))
    if (auto separator = authored.find('.'); separator != llvm::StringRef::npos)
      return authored.drop_front(separator + 1);
  return path;
}

} // namespace talos

#endif
