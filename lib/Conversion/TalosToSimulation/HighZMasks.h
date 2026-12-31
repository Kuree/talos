//===- HighZMasks.h - The high-impedance bits of two-state drivers -*- C++ -*-//
//
// With --two-state, plain shared nets resolve as the bitwise OR of their
// drivers without z masks. Where a released bit does not read 0 (tri1, pullup,
// wand/triand, trireg, mixed strengths, or switch-joined nets), a driver's
// z-bit mask is taken from the form of the driver expression itself, or
// reported once as unknown when an untracked z may reach it (IEEE 1800-2023
// 6.6.1).
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_LIB_CONVERSION_TALOSTOSIMULATION_HIGHZMASKS_H
#define TALOS_LIB_CONVERSION_TALOSTOSIMULATION_HIGHZMASKS_H

#include "Detail.h"
#include "PrepareTopology.h"
#include "talos/Analysis/NetConnectivityAnalysis.h"
#include "talos/Analysis/SourcePurityAnalysis.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/EquivalenceClasses.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/ADT/Twine.h"

#include <cassert>
#include <optional>
#include <string>

namespace talos::simlowering {

struct HighZNetDriverSpan {
  ::mlir::Operation *unit = nullptr;
  uint64_t netId = 0;
  uint64_t offset = 0;
  uint64_t width = 0;
  sim::Strength strength0 = sim::Strength::Strong;
  sim::Strength strength1 = sim::Strength::Strong;
};

struct HighZNetTopology {
  sim::SimDesignOp design;
  ::llvm::ArrayRef<HighZNetDriverSpan> driverSpans;
  const ::llvm::DenseSet<uint64_t> *clockedNets = nullptr;
};

/// Explicit outcome of analyzing one driver for high-impedance bits.
struct HighZMaskResult {
  enum class Kind : uint8_t { NoZ, Exact, Unknown };
  Kind kind = Kind::NoZ;
  ::mlir::Operation *mask = nullptr;
  std::string source;

  static HighZMaskResult noZ() { return {Kind::NoZ, nullptr, {}}; }
  static HighZMaskResult exact(::mlir::Operation *mask) {
    assert(mask && "exact high-z mask must be non-null");
    return {Kind::Exact, mask, {}};
  }
  static HighZMaskResult unknown(const ::llvm::Twine &source) {
    return {Kind::Unknown, nullptr, source.str()};
  }

  bool isNoZ() const { return kind == Kind::NoZ; }
  bool isExact() const { return kind == Kind::Exact; }
  bool isUnknown() const { return kind == Kind::Unknown; }
};

class HighZMasks {
public:
  HighZMasks(ir::SVRootSymbolOp semanticRoot,
             const ::llvm::StringMap<::mlir::Operation *> &symbols,
             const ::llvm::StringMap<DescriptorInfo> &descriptors,
             const PreparedPortAliases &ports);

  bool hasTwoStates() const { return twoStates; }
  void setNetTopology(HighZNetTopology netTopology) { topology = netTopology; }

  /// Analyzes a continuous assignment, net declaration assignment, or port
  /// connection and returns NoZ, Exact, or Unknown.
  HighZMaskResult analyzeDriver(::mlir::Operation *driver);

  /// Wraps `driver`'s value expression with its exact mask expression.
  void attachMask(::mlir::Operation *driver, ::mlir::Operation *mask);

private:
  static ::mlir::Operation *getDriverValue(::mlir::Operation *driver);

  HighZMaskResult getMask(::mlir::Operation *expression);
  HighZMaskResult getSignalMask(::mlir::StringRef path);

  bool mayProduceZ(::mlir::Operation *root,
                   ::mlir::Operation *localScope = nullptr);
  bool subroutineMayProduceZ(ir::SVSubroutineSymbolOp callee);
  bool signalMayHoldZ(::mlir::StringRef path,
                      std::optional<std::pair<uint64_t, uint64_t>> slice = {});
  bool netMayHoldZ(const DescriptorInfo &descriptor,
                   std::optional<std::pair<uint64_t, uint64_t>> slice = {});

  ::mlir::Operation *copy(::mlir::Operation *operation);
  ::mlir::Operation *rebuild(::mlir::Operation *shape,
                             ::llvm::ArrayRef<::mlir::Operation *> children);
  template <typename OpTy>
  OpTy create(::mlir::Operation *source, ::mlir::Type type,
              ::llvm::ArrayRef<::mlir::NamedAttribute> attributes,
              ::llvm::ArrayRef<::mlir::Operation *> children);
  ::mlir::Operation *constant(::mlir::Operation *source, ::mlir::Type type,
                              const ::llvm::APInt &value);
  ::mlir::Operation *orZero(::mlir::Operation *mask, ::mlir::Operation *source);
  ::mlir::StringRef getNetName(::mlir::StringRef path) const;
  std::string describeSource(::mlir::Operation *expression) const;
  void indexSignals();

  ir::SVRootSymbolOp semanticRoot;
  const ::llvm::StringMap<::mlir::Operation *> &symbols;
  const ::llvm::StringMap<DescriptorInfo> &descriptors;
  const PreparedPortAliases &ports;
  analysis::SourcePurityAnalysis purity;
  bool twoStates = false;

  HighZNetTopology topology;
  ::mlir::Region scratch;
  ::mlir::OpBuilder builder;
  uint64_t created = 0;
  HighZMaskResult placeholderResult = HighZMaskResult::noZ();

  bool indexed = false;
  std::optional<analysis::NetConnectivityAnalysis> staticConn;
  ::llvm::EquivalenceClasses<uint64_t> switchGroups;
  ::llvm::DenseMap<uint64_t, sim::NetResolutionKind> netKinds;
  ::llvm::DenseMap<uint64_t, ::llvm::SmallVector<const HighZNetDriverSpan *, 2>>
      directNetDrivers;
  ::llvm::DenseSet<uint64_t> clockedGroups;
  ::llvm::DenseMap<uint64_t, ::llvm::SmallVector<::mlir::Operation *, 1>>
      forcedNetGroupExprs;

  ::llvm::StringMap<::llvm::SmallVector<::mlir::Operation *, 2>> varWriteExprs;
  ::llvm::StringMap<::llvm::SmallVector<std::string, 1>> varWritePaths;
  ::llvm::StringSet<> varOpaqueWrite;

  ::llvm::StringMap<bool> signalMemo;
  ::llvm::StringSet<> visitingVars;
  ::llvm::DenseSet<uint64_t> visitingNets;
  ::llvm::DenseMap<::mlir::Operation *, bool> subroutineMemo;
  ::llvm::DenseSet<::mlir::Operation *> visitingSubroutines;
  bool hitCycle = false;
};

} // namespace talos::simlowering

#endif // TALOS_LIB_CONVERSION_TALOSTOSIMULATION_HIGHZMASKS_H
