//===- ContextCache.cpp - Per-MLIRContext compiler caches -----------------===//

#include "talos/Support/ContextCache.h"

#include "mlir/IR/BuiltinDialect.h"
#include "mlir/IR/DialectInterface.h"
#include "mlir/IR/DialectRegistry.h"
#include "llvm/ADT/DenseMap.h"

#include <mutex>

using namespace mlir;

namespace talos {

namespace {

/// Backs getOrCreateContextCache. BuiltinDialect owns this interface, so the
/// cache is destroyed automatically with its MLIRContext without depending on
/// any Talos dialect.
struct ContextCacheStore : public DialectInterface::Base<ContextCacheStore> {
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(ContextCacheStore)
  explicit ContextCacheStore(Dialect *dialect) : Base(dialect) {}
  std::mutex mutex;
  llvm::DenseMap<const void *, std::shared_ptr<void>> caches;
};

} // namespace

void registerContextCache(DialectRegistry &registry) {
  registry.addExtension(+[](MLIRContext *, BuiltinDialect *dialect) {
    if (!dialect->getRegisteredInterface<ContextCacheStore>())
      dialect->addInterfaces<ContextCacheStore>();
  });
}

void attachContextCache(MLIRContext *context) {
  if (!context)
    return;
  auto *builtin = context->getLoadedDialect<BuiltinDialect>();
  if (!builtin || builtin->getRegisteredInterface<ContextCacheStore>())
    return;
  builtin->addInterfaces<ContextCacheStore>();
}

std::shared_ptr<void>
getOrCreateContextCache(MLIRContext *context, const void *key,
                        llvm::function_ref<std::shared_ptr<void>()> make) {
  auto *builtin =
      context ? context->getLoadedDialect<BuiltinDialect>() : nullptr;
  auto *store =
      builtin ? builtin->getRegisteredInterface<ContextCacheStore>() : nullptr;
  if (!store)
    return make();
  std::lock_guard<std::mutex> lock(store->mutex);
  std::shared_ptr<void> &cache = store->caches[key];
  if (!cache)
    cache = make();
  return cache;
}

} // namespace talos
