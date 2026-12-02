//===- CaseLayout.h - Decoded child layout of case statements -*- C++ -*-===//
//
// The case, pattern case and randcase operations keep their children as one
// flat list. Each layout below decodes that list once, owns the children and
// answers every query in constant time. Positions are stored as indices so the
// layouts stay valid when moved.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_DIALECT_TALOS_CASELAYOUT_H
#define TALOS_DIALECT_TALOS_CASELAYOUT_H

#include "mlir/IR/Operation.h"

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/SmallVector.h"

#include <cstdint>

namespace talos::ir {

/// Children of a `case`: selector, every item's labels, every item body, then
/// the default body when present.
class CaseLayout {
public:
  mlir::Operation *selector() const { return children.front(); }
  uint64_t itemCount() const { return labelStarts.size() - 1; }
  llvm::ArrayRef<mlir::Operation *> labels(uint64_t item) const & {
    return llvm::ArrayRef(children).slice(
        labelStarts[item], labelStarts[item + 1] - labelStarts[item]);
  }
  llvm::ArrayRef<mlir::Operation *> labels(uint64_t item) const && = delete;
  /// Item bodies in item order, without the default body.
  llvm::ArrayRef<mlir::Operation *> bodies() const & {
    return llvm::ArrayRef(children).slice(labelStarts.back(), itemCount());
  }
  llvm::ArrayRef<mlir::Operation *> bodies() const && = delete;
  mlir::Operation *body(uint64_t item) const { return bodies()[item]; }
  /// The default body, or nullptr when the statement has none.
  mlir::Operation *defaultBody() const {
    return hasDefault ? children.back() : nullptr;
  }
  /// Every item body followed by the default body.
  llvm::ArrayRef<mlir::Operation *> statements() const & {
    return llvm::ArrayRef(children).drop_front(labelStarts.back());
  }
  llvm::ArrayRef<mlir::Operation *> statements() const && = delete;

private:
  friend class SVCaseStatementOp;
  llvm::SmallVector<mlir::Operation *> children;
  /// labelStarts[i] is the index of item i's first label; the last entry is
  /// the index of the first body.
  llvm::SmallVector<uint64_t> labelStarts;
  bool hasDefault = false;
};

/// Children of a pattern `case`: selector, each item's pattern then its
/// optional filter, every item body, then the default body when present.
class PatternCaseLayout {
public:
  mlir::Operation *selector() const { return children.front(); }
  uint64_t itemCount() const { return patternIndices.size() - 1; }
  mlir::Operation *pattern(uint64_t item) const {
    return children[patternIndices[item]];
  }
  /// The item's filter expression, or nullptr when it has none.
  mlir::Operation *filter(uint64_t item) const {
    uint64_t next = patternIndices[item] + 1;
    return next < patternIndices[item + 1] ? children[next] : nullptr;
  }
  /// Item bodies in item order, without the default body.
  llvm::ArrayRef<mlir::Operation *> bodies() const & {
    return llvm::ArrayRef(children).slice(patternIndices.back(), itemCount());
  }
  llvm::ArrayRef<mlir::Operation *> bodies() const && = delete;
  mlir::Operation *body(uint64_t item) const { return bodies()[item]; }
  /// The default body, or nullptr when the statement has none.
  mlir::Operation *defaultBody() const {
    return hasDefault ? children.back() : nullptr;
  }
  /// Every item body followed by the default body.
  llvm::ArrayRef<mlir::Operation *> statements() const & {
    return llvm::ArrayRef(children).drop_front(patternIndices.back());
  }
  llvm::ArrayRef<mlir::Operation *> statements() const && = delete;

private:
  friend class SVPatternCaseStatementOp;
  llvm::SmallVector<mlir::Operation *> children;
  /// patternIndices[i] is the index of item i's pattern; the last entry is the
  /// index of the first body.
  llvm::SmallVector<uint64_t> patternIndices;
  bool hasDefault = false;
};

/// Children of a `randcase`: every item's weight, then every item body.
class RandCaseLayout {
public:
  uint64_t itemCount() const { return children.size() / 2; }
  llvm::ArrayRef<mlir::Operation *> weights() const & {
    return llvm::ArrayRef(children).take_front(itemCount());
  }
  llvm::ArrayRef<mlir::Operation *> weights() const && = delete;
  mlir::Operation *weight(uint64_t item) const { return weights()[item]; }
  llvm::ArrayRef<mlir::Operation *> bodies() const & {
    return llvm::ArrayRef(children).take_back(itemCount());
  }
  llvm::ArrayRef<mlir::Operation *> bodies() const && = delete;
  mlir::Operation *body(uint64_t item) const { return bodies()[item]; }

private:
  friend class SVRandCaseStatementOp;
  llvm::SmallVector<mlir::Operation *> children;
};

} // namespace talos::ir

#endif // TALOS_DIALECT_TALOS_CASELAYOUT_H
