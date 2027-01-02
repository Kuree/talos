//===- GraphAlgorithms.h - Shared graph algorithms -------------*- C++ -*-===//
#ifndef TALOS_ANALYSIS_GRAPHALGORITHMS_H
#define TALOS_ANALYSIS_GRAPHALGORITHMS_H
#include "mlir/Support/LLVM.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallVector.h"
#include <algorithm>
#include <functional>
#include <optional>
namespace talos::analysis {
/// Iterative Tarjan strongly connected components.
///
/// Recursion is deliberately avoided: generated process CFGs reach tens of
/// thousands of blocks, which overflows the stack long before it exhausts
/// memory. Components come back in reverse topological order with sorted
/// members, so every caller gets a deterministic result.
template <typename Node, typename Compare = std::less<Node>>
::mlir::SmallVector<::mlir::SmallVector<Node>>
computeStronglyConnectedComponents(
    ::mlir::ArrayRef<Node> nodes,
    const ::llvm::DenseMap<Node, ::mlir::SmallVector<Node>> &adjacency,
    Compare compare = {}) {
  ::llvm::DenseMap<Node, unsigned> index, lowlink;
  ::llvm::DenseSet<Node> onStack;
  ::mlir::SmallVector<Node> tarjanStack;
  unsigned nextIndex = 0;
  ::mlir::SmallVector<::mlir::SmallVector<Node>> components;

  struct Frame {
    Node node;
    size_t nextSuccessor = 0;
    std::optional<Node> parent;
  };
  for (Node root : nodes) {
    if (index.count(root))
      continue;
    index[root] = lowlink[root] = nextIndex++;
    tarjanStack.push_back(root);
    onStack.insert(root);
    ::mlir::SmallVector<Frame> dfs{{root, 0, std::nullopt}};
    while (!dfs.empty()) {
      Frame &frame = dfs.back();
      auto found = adjacency.find(frame.node);
      ::mlir::ArrayRef<Node> successors =
          found == adjacency.end() ? ::mlir::ArrayRef<Node>()
                                   : ::mlir::ArrayRef<Node>(found->second);
      if (frame.nextSuccessor < successors.size()) {
        Node successor = successors[frame.nextSuccessor++];
        if (!index.count(successor)) {
          index[successor] = lowlink[successor] = nextIndex++;
          tarjanStack.push_back(successor);
          onStack.insert(successor);
          dfs.push_back({successor, 0, frame.node});
        } else if (onStack.contains(successor)) {
          lowlink[frame.node] = std::min(lowlink[frame.node], index[successor]);
        }
        continue;
      }

      Node node = frame.node;
      std::optional<Node> parent = frame.parent;
      dfs.pop_back();
      if (parent)
        lowlink[*parent] = std::min(lowlink[*parent], lowlink[node]);
      if (lowlink[node] != index[node])
        continue;
      ::mlir::SmallVector<Node> component;
      while (true) {
        Node member = tarjanStack.pop_back_val();
        onStack.erase(member);
        component.push_back(member);
        if (member == node)
          break;
      }
      ::llvm::sort(component, compare);
      components.push_back(std::move(component));
    }
  }
  return components;
}

/// Deterministic dense union-find over `[0, size)` using iterative path
/// compression and minimum-index representatives.
class DenseDisjointSet {
public:
  explicit DenseDisjointSet(unsigned size) : parents(size) {
    for (unsigned index = 0; index != size; ++index)
      parents[index] = index;
  }

  unsigned find(unsigned id) {
    unsigned root = id;
    while (parents[root] != root)
      root = parents[root];
    while (parents[id] != id) {
      unsigned next = parents[id];
      parents[id] = root;
      id = next;
    }
    return root;
  }

  unsigned find(unsigned id) const {
    while (parents[id] != id)
      id = parents[id];
    return id;
  }

  bool unite(unsigned lhs, unsigned rhs) {
    unsigned lhsRoot = find(lhs);
    unsigned rhsRoot = find(rhs);
    if (lhsRoot == rhsRoot)
      return false;
    parents[std::max(lhsRoot, rhsRoot)] = std::min(lhsRoot, rhsRoot);
    return true;
  }

private:
  ::mlir::SmallVector<unsigned> parents;
};

/// Deterministic sparse union-find over arbitrary integer keys using iterative
/// path compression and minimum-key representatives.
template <typename Key> class SparseDisjointSet {
public:
  Key find(Key value) {
    parents.try_emplace(value, value);
    Key root = value;
    while (parents.lookup(root) != root)
      root = parents.lookup(root);
    while (parents.lookup(value) != value) {
      Key next = parents.lookup(value);
      parents[value] = root;
      value = next;
    }
    return root;
  }

  std::optional<Key> lookupRoot(Key value) const {
    auto it = parents.find(value);
    if (it == parents.end())
      return std::nullopt;
    while (it->second != value) {
      value = it->second;
      it = parents.find(value);
    }
    return value;
  }

  bool unite(Key lhs, Key rhs) {
    Key lhsRoot = find(lhs);
    Key rhsRoot = find(rhs);
    if (lhsRoot == rhsRoot)
      return false;
    parents[std::max(lhsRoot, rhsRoot)] = std::min(lhsRoot, rhsRoot);
    return true;
  }

private:
  ::llvm::DenseMap<Key, Key> parents;
};

} // namespace talos::analysis
#endif
