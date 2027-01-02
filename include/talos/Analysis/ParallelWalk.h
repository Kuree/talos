//===- ParallelWalk.h - Concurrent IR inventories in walk order -*- C++ -*-===//

#ifndef TALOS_ANALYSIS_PARALLELWALK_H
#define TALOS_ANALYSIS_PARALLELWALK_H

#include "talos/Analysis/SymbolUses.h"

#include "mlir/IR/Operation.h"
#include "mlir/IR/SymbolTable.h"
#include "mlir/IR/Threading.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/Support/SaveAndRestore.h"
#include "llvm/Support/ThreadPool.h"

#include <algorithm>
#include <atomic>
#include <optional>
#include <vector>

namespace talos::analysis {

namespace detail {
inline thread_local unsigned parallelWalkDepth = 0;

/// Whether the calling thread is a worker of `context`'s thread pool.
/// Every Talos MLIRContext uses llvm::DefaultThreadPool (its built-in pool or
/// the driver's shared pool). Querying isWorkerThread() directly avoids
/// platform-specific thread-name APIs, which are best-effort on Windows.
inline bool isContextWorkerThread(mlir::MLIRContext *context) {
  return static_cast<const llvm::DefaultThreadPool &>(context->getThreadPool())
      .isWorkerThread();
}
} // namespace detail

/// Runs `func(index)` for each index in [0, count), handing workers
/// contiguous chunks. mlir::parallelFor orders diagnostics per element under a
/// lock, which dominates when there are many small elements.
template <typename Func>
void parallelForChunked(mlir::MLIRContext *context, size_t count, Func &&func) {
  constexpr size_t maxChunks = 256;
  size_t chunks = std::min(count, maxChunks);
  llvm::SaveAndRestore<unsigned> outerGuard(detail::parallelWalkDepth,
                                            detail::parallelWalkDepth + 1);
  mlir::parallelFor(context, 0, chunks, [&](size_t chunk) {
    llvm::SaveAndRestore<unsigned> workerGuard(detail::parallelWalkDepth,
                                               detail::parallelWalkDepth + 1);
    for (size_t index = count * chunk / chunks,
                end = count * (chunk + 1) / chunks;
         index != end; ++index)
      func(index);
  });
}

/// Below this many children, a serial walk is cheaper than scheduling.
inline constexpr size_t kParallelWalkMinChildren = 128;

/// Only whole-module and whole-design walks outside worker threads fan out.
/// Analyses also run inside per-function workers, where a nested task group
/// would contend with the pool; there the walk stays serial.
inline bool walksConcurrently(mlir::Operation *root, size_t children) {
  mlir::MLIRContext *context = root->getContext();
  return children >= kParallelWalkMinChildren &&
         context->isMultithreadingEnabled() && detail::parallelWalkDepth == 0 &&
         !detail::isContextWorkerThread(context) &&
         root->hasTrait<mlir::OpTrait::SymbolTable>();
}

/// One unit of a concurrent walk: an operation's subtree, or just itself.
struct WalkItem {
  mlir::Operation *operation;
  bool selfOnly;
};

/// The units of a walk of `root`, in its visiting order. A large symbol table
/// among the children, such as the single design of a module, contributes its
/// own children, so that a walk from the module fans out over the design.
template <mlir::WalkOrder Order>
llvm::SmallVector<WalkItem> planConcurrentWalk(mlir::Operation *root) {
  llvm::SmallVector<WalkItem> items;
  for (mlir::Region &region : root->getRegions())
    for (mlir::Block &block : region)
      for (mlir::Operation &child : block) {
        bool expand = child.hasTrait<mlir::OpTrait::SymbolTable>() &&
                      child.getNumRegions() == 1 &&
                      child.getRegion(0).hasOneBlock();
        if (expand) {
          mlir::Block &body = child.getRegion(0).front();
          expand = llvm::hasNItemsOrMore(body, kParallelWalkMinChildren);
        }
        if (!expand) {
          items.push_back({&child, false});
          continue;
        }
        if (Order == mlir::WalkOrder::PreOrder)
          items.push_back({&child, true});
        for (mlir::Operation &nested : child.getRegion(0).front())
          items.push_back({&nested, false});
        if (Order == mlir::WalkOrder::PostOrder)
          items.push_back({&child, true});
      }
  return items;
}

/// Returns the `OpT` operations under `root`, `root` included, for which
/// `select` holds, in the order `root->walk<Order>` visits them. The subtrees
/// of a module's or design's children are walked concurrently, so `select`
/// may only read IR. Gathering first and then rewriting serially in this order
/// gives the same result as rewriting during a single walk.
template <typename OpT, mlir::WalkOrder Order = mlir::WalkOrder::PostOrder,
          typename Select>
llvm::SmallVector<OpT> collectInWalkOrder(mlir::Operation *root,
                                          Select &&select) {
  llvm::SmallVector<OpT> result;
  llvm::SmallVector<WalkItem> items = planConcurrentWalk<Order>(root);
  if (!walksConcurrently(root, items.size())) {
    root->walk<Order>([&](OpT op) {
      if (select(op))
        result.push_back(op);
    });
    return result;
  }
  auto self = llvm::dyn_cast<OpT>(root);
  if (Order == mlir::WalkOrder::PreOrder && self && select(self))
    result.push_back(self);
  llvm::SmallVector<llvm::SmallVector<OpT, 0>> found(items.size());
  parallelForChunked(root->getContext(), items.size(), [&](size_t index) {
    const WalkItem &item = items[index];
    if (item.selfOnly) {
      if (auto op = llvm::dyn_cast<OpT>(item.operation); op && select(op))
        found[index].push_back(op);
      return;
    }
    item.operation->walk<Order>([&](OpT op) {
      if (select(op))
        found[index].push_back(op);
    });
  });
  for (auto &ops : found)
    llvm::append_range(result, ops);
  if (Order == mlir::WalkOrder::PostOrder && self && select(self))
    result.push_back(self);
  return result;
}

template <typename OpT, mlir::WalkOrder Order = mlir::WalkOrder::PostOrder>
llvm::SmallVector<OpT> collectInWalkOrder(mlir::Operation *root) {
  return collectInWalkOrder<OpT, Order>(root, [](OpT) { return true; });
}

/// Whether any `OpT` under `root`, `root` included, satisfies `select`.
/// Children's subtrees are searched concurrently; `select` may only read IR.
template <typename OpT, typename Select>
bool anyNested(mlir::Operation *root, Select &&select) {
  if (auto self = llvm::dyn_cast<OpT>(root); self && select(self))
    return true;
  llvm::SmallVector<WalkItem> items =
      planConcurrentWalk<mlir::WalkOrder::PostOrder>(root);
  if (!walksConcurrently(root, items.size()))
    return root
        ->walk([&](OpT op) {
          return select(op) ? mlir::WalkResult::interrupt()
                            : mlir::WalkResult::advance();
        })
        .wasInterrupted();
  std::atomic<bool> found = false;
  parallelForChunked(root->getContext(), items.size(), [&](size_t index) {
    if (found)
      return;
    const WalkItem &item = items[index];
    if (item.selfOnly) {
      if (auto op = llvm::dyn_cast<OpT>(item.operation); op && select(op))
        found = true;
      return;
    }
    if (item.operation
            ->walk([&](OpT op) {
              return select(op) ? mlir::WalkResult::interrupt()
                                : mlir::WalkResult::advance();
            })
            .wasInterrupted())
      found = true;
  });
  return found;
}

/// mlir::SymbolTable::getSymbolUses(region), in the same order, with the
/// subtrees of a module's or design's children scanned concurrently: first what
/// the children's own attributes name, in order, and then their nested uses,
/// the last child first. An attribute walk per operation makes these scans
/// costly.
inline std::optional<mlir::SymbolTable::UseRange>
getSymbolUsesConcurrently(mlir::Region *region) {
  llvm::SmallVector<mlir::Operation *> children;
  for (mlir::Operation &child : region->getOps())
    children.push_back(&child);
  if (!walksConcurrently(region->getParentOp(), children.size()))
    return SymbolUseScanner().getSymbolUses(region);
  llvm::SmallVector<std::optional<mlir::SymbolTable::UseRange>> found(
      children.size());
  parallelForChunked(region->getContext(), children.size(), [&](size_t index) {
    found[index] = SymbolUseScanner().getSymbolUses(children[index]);
  });
  std::vector<mlir::SymbolTable::SymbolUse> uses;
  for (auto [child, childUses] : llvm::zip_equal(children, found)) {
    if (!childUses)
      return std::nullopt;
    for (const mlir::SymbolTable::SymbolUse &use : *childUses) {
      if (use.getUser() != child)
        break;
      uses.push_back(use);
    }
  }
  for (auto [child, childUses] :
       llvm::reverse(llvm::zip_equal(children, found)))
    for (const mlir::SymbolTable::SymbolUse &use : *childUses)
      if (use.getUser() != child)
        uses.push_back(use);
  return mlir::SymbolTable::UseRange(std::move(uses));
}

/// The children of `root`, in order, with an operation in their subtree,
/// themselves included, that satisfies `select`. Subtrees are searched
/// concurrently; `select` may only read IR. A partial dialect conversion of
/// just these children legalizes the same operations in the same order as a
/// conversion of `root`, when `select` matches every illegal operation.
template <typename Select>
llvm::SmallVector<mlir::Operation *> childrenContaining(mlir::Operation *root,
                                                        Select &&select) {
  llvm::SmallVector<mlir::Operation *> children;
  for (mlir::Region &region : root->getRegions())
    for (mlir::Block &block : region)
      for (mlir::Operation &child : block)
        children.push_back(&child);
  llvm::SmallVector<char> contains(children.size(), false);
  auto search = [&](size_t index) {
    contains[index] = children[index]
                          ->walk([&](mlir::Operation *operation) {
                            return select(operation)
                                       ? mlir::WalkResult::interrupt()
                                       : mlir::WalkResult::advance();
                          })
                          .wasInterrupted();
  };
  if (walksConcurrently(root, children.size()))
    parallelForChunked(root->getContext(), children.size(), search);
  else
    for (size_t index = 0; index != children.size(); ++index)
      search(index);
  llvm::SmallVector<mlir::Operation *> result;
  for (auto [index, child] : llvm::enumerate(children))
    if (contains[index])
      result.push_back(child);
  return result;
}

} // namespace talos::analysis

#endif // TALOS_ANALYSIS_PARALLELWALK_H
