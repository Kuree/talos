//===- ContextCache.h - Per-MLIRContext compiler caches ---------*- C++ -*-===//
//
// Stores caches owned by an MLIRContext via a BuiltinDialect interface so that
// process-wide globals never retain IR pointers and cached objects are
// destroyed automatically when their context is destroyed.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_SUPPORT_CONTEXTCACHE_H
#define TALOS_SUPPORT_CONTEXTCACHE_H

#include "mlir/IR/MLIRContext.h"
#include "llvm/ADT/STLFunctionalExtras.h"

#include <memory>

namespace mlir {
class DialectRegistry;
} // namespace mlir

namespace talos {

/// Register the context-cache interface extension on BuiltinDialect.
void registerContextCache(mlir::DialectRegistry &registry);

/// Attach the context-cache interface to `context`'s BuiltinDialect if not
/// already present. Call serially before entering multithreaded execution.
void attachContextCache(mlir::MLIRContext *context);

/// Return the cache stored under `key` in `context`, creating it with `make`
/// on first access. Falls back to a transient instance if the interface was
/// not attached to `context`.
std::shared_ptr<void>
getOrCreateContextCache(mlir::MLIRContext *context, const void *key,
                        llvm::function_ref<std::shared_ptr<void>()> make);

/// Return the per-context singleton instance of `T` owned by `context`.
template <typename T>
std::shared_ptr<T> getContextCache(mlir::MLIRContext *context) {
  // Mutable, so identical-data folding (/OPT:ICF) cannot merge two types' keys.
  static char key;
  return std::static_pointer_cast<T>(
      getOrCreateContextCache(context, &key, []() -> std::shared_ptr<void> {
        return std::make_shared<T>();
      }));
}

} // namespace talos

#endif // TALOS_SUPPORT_CONTEXTCACHE_H
