//===- FallbackExplainStore.h - Per-context explain state -------*- C++ -*-===//
//
// Owns the deduplication state for `--explain-scheduler` on NativeDialect so
// it lives as long as its MLIRContext rather than leaking across independent
// compilations in the same process.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_LIB_DIALECT_NATIVE_FALLBACKEXPLAINSTORE_H
#define TALOS_LIB_DIALECT_NATIVE_FALLBACKEXPLAINSTORE_H

#include "mlir/IR/DialectInterface.h"
#include "llvm/ADT/StringSet.h"

#include <mutex>

namespace talos::native::detail {

struct FallbackExplainStore final
    : mlir::DialectInterface::Base<FallbackExplainStore> {
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(FallbackExplainStore)
  explicit FallbackExplainStore(mlir::Dialect *dialect) : Base(dialect) {}

  std::mutex mutex;
  llvm::StringSet<> printed;
  bool explained = false;
};

} // namespace talos::native::detail

#endif // TALOS_LIB_DIALECT_NATIVE_FALLBACKEXPLAINSTORE_H
