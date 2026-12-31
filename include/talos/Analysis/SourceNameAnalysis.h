//===- SourceNameAnalysis.h - Names in inferred waits ----------*- C++ -*-===//
#ifndef TALOS_ANALYSIS_SOURCENAMEANALYSIS_H
#define TALOS_ANALYSIS_SOURCENAMEANALYSIS_H

#include "mlir/IR/BuiltinAttributes.h"
#include "talos/Dialect/Simulation/WaitReadTable.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SmallVector.h"
#include <memory>

namespace talos::analysis {

/// What an implicit wait observes at a static prefix (9.2.2.2.1).
/// A two-state member of a four-state packed aggregate converts on read
/// (7.2.1, 7.3.1). Use a negative width for such a part in the IR.
struct SensitivityRead {
  uint64_t offset, width;
  bool toBits = false;
  bool operator==(const SensitivityRead &other) const {
    return offset == other.offset && width == other.width &&
           toBits == other.toBits;
  }
  static SensitivityRead decode(int64_t offset, int64_t width) {
    return {static_cast<uint64_t>(offset),
            width < 0 ? 0 - static_cast<uint64_t>(width)
                      : static_cast<uint64_t>(width),
            width < 0};
  }
};
using SensitivityReads = ::llvm::SmallVector<SensitivityRead, 1>;
/// The longest static prefix of one read of a variable (9.2.2.2.1, 11.5.3), in
/// a block or in a function that it calls.
struct VariableRead {
  /// The part of the variable, and then that of the element that each key
  /// selects, in storage bits. A width of UINT64_MAX stands for the whole
  /// value. Each part but the last is the array that the next key indexes.
  SensitivityReads parts{{0, UINT64_MAX}};
  /// An integer or a string, or a unit attribute for an index with X or Z bits.
  ::llvm::SmallVector<::mlir::Attribute, 1> keys;
  /// Constant bounds outside of the value leave nothing of an element (7.4.5,
  /// 11.5.1).
  bool nothing = false;
  bool operator==(const VariableRead &other) const {
    return parts == other.parts && keys == other.keys &&
           nothing == other.nothing;
  }
  bool isWhole() const {
    return keys.empty() && parts.front().width == UINT64_MAX;
  }
};
VariableRead selectVariableRead(const VariableRead &base,
                                const VariableRead &read);

/// PossibleWrite is a write whose address is not proved. It excludes no read.
enum class NameUse : uint8_t { Read, Write, PossibleWrite };
/// The path is empty for a member of an object that no name shows.
struct SourceName {
  mlir::Operation *symbol, *source;
  mlir::StringAttr path;
  VariableRead part;
  NameUse use;
  sim::WaitReadKind readKind = sim::WaitReadKind::Variable;
  sim::WaitSampleContext sampleContext = sim::WaitSampleContext::Live;
  mlir::Operation *sample = nullptr;
  /// True for nonblocking assignments and writes inside fork...join_none,
  /// which take effect after the procedure has suspended (9.2.2.2.1, 10.4.2,
  /// 13.4.4).
  bool deferred = false;
  /// Member accesses after the static prefix. Each receiver is read again
  /// when a procedural continuous assignment waits (4.9.2).
  mlir::ArrayAttr members = {};
  /// Edges that extended a property path. Traversing one twice would
  /// require a different path for every depth of recursion.
  llvm::SmallVector<mlir::Operation *, 0> through = {};
  bool writes() const { return use == NameUse::Write; }
  bool mayWrite() const { return use != NameUse::Read; }
  bool isTrigger() const {
    return !mayWrite() && readKind == sim::WaitReadKind::Trigger;
  }
  bool operator==(const SourceName &other) const {
    return symbol == other.symbol && path == other.path && part == other.part &&
           use == other.use && deferred == other.deferred &&
           readKind == other.readKind && sampleContext == other.sampleContext &&
           sample == other.sample && members == other.members;
  }
};

struct NameSummary {
  struct Binding {
    mlir::Operation *formal;
    SourceName actual;
    bool fixed, byRef;
  };
  struct Call {
    NameSummary *callee;
    llvm::SmallVector<Binding, 1> bindings;
    llvm::StringRef receiver;
    bool method = false;
    bool sameAlternative = false;
    /// The call runs after the procedure has suspended (13.4.4, 16.4.1).
    bool deferred = false;
    /// A history samples what the function reads at the clock tick (16.9.3).
    sim::WaitSampleContext sampleContext = sim::WaitSampleContext::Live;
    mlir::Operation *history = nullptr;
    /// An interface call reads the instance selected by this handle (25.9).
    mlir::Operation *interfaceBody = nullptr;
    mlir::StringAttr interfaceKey = {};
    std::unique_ptr<SourceName> interfaceHandle = {};
  };
  /// The methods that one call can run.
  struct Dispatch : llvm::SmallVector<Call, 1> {
    /// The object may also have a class for which the call runs none.
    bool mayDoNothing = false;
  };
  mlir::Operation *source = nullptr;
  llvm::SmallVector<SourceName, 2> names;
  llvm::SmallVector<Dispatch, 0> calls;
  llvm::SmallVector<Binding, 0> copies;
  llvm::DenseSet<mlir::Operation *> locals;
  // True only after checking the expressions and all reachable callees.
  bool complete = false;
  /// Whether the code can write storage that no name shows, such as a member
  /// behind a virtual interface (25.9) or what foreign code writes (35.5.3).
  bool writesUnnamed = false;
  /// The same for writes that take effect after the procedure has suspended.
  bool defersUnnamed = false;
  // Hash-bucketed index into `names` for O(1) deduplication in `add`.
  llvm::DenseMap<size_t, uint32_t> nameBuckets;
  llvm::SmallVector<uint32_t, 0> nameChain;
  void add(SourceName name);
};

/// Propagate reads and writes through each call with its own actuals, before
/// excluding variables written by the caller (9.2.2.2.1, 13.5.2).
mlir::LogicalResult resolveSourceNames(mlir::Operation *root,
                                       llvm::ArrayRef<NameSummary *> functions);
} // namespace talos::analysis
#endif
