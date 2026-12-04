//===- ClassPath.h - Private components of compiler paths -------*- C++ -*-===//

#ifndef TALOS_DIALECT_CLASSPATH_H
#define TALOS_DIALECT_CLASSPATH_H

#include "llvm/ADT/StringRef.h"

namespace talos {

// Compiler paths double as identities in IR maps, so the importer adds
// private components where authored paths collide:
//  - a first segment `$class.<discriminator>.` for classes declared with the
//    same name in several compilation units or specializations with the same
//    printable arguments, and their descendants;
//  - a `.$shadow.<ordinal>` component for a declaration whose authored path
//    also names another declaration: an item of an unnamed block, which
//    cannot be referenced hierarchically (IEEE 1800-2023 9.3.4), or a member
//    of one of several compilation units that declare the same name.
// The importer records the authored spelling of such a path next to it
// (`display_hierarchical_name`, `system_scope_display_path`,
// `block_display_path`), and user-visible output prints that spelling rather
// than recovering it from the compiler path.
inline constexpr llvm::StringLiteral privateClassPathPrefix = "$class.";
inline constexpr llvm::StringLiteral privateShadowPathComponent = ".$shadow.";
inline constexpr llvm::StringLiteral classVPILocalNameAttr = "vpi_class_local_name";

/// Drops the class discriminator, so that compiler checks can recognize a
/// built-in class such as std::mailbox by its path.
inline llvm::StringRef authoredClassPath(llvm::StringRef path) {
  llvm::StringRef authored = path;
  if (authored.consume_front(privateClassPathPrefix))
    if (auto separator = authored.find('.'); separator != llvm::StringRef::npos)
      return authored.drop_front(separator + 1);
  return path;
}

} // namespace talos

#endif
