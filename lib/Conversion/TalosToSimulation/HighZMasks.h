//===- HighZMasks.h - The high-impedance bits of two-state drivers -*- C++ -*-//
//
// With --two-state, plain shared nets resolve as the bitwise OR of their
// drivers without z masks. Where a released bit does not read 0 (tri1, pullup,
// wand/triand, trireg, mixed strengths, or switch-joined nets), a driver whose
// released bits are visible in its own form gets an exact mask; every other
// driver counts released bits as 0 and warns once iff the design contains any
// possible source of z (IEEE 1800-2023 6.6.1).
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_LIB_CONVERSION_TALOSTOSIMULATION_HIGHZMASKS_H
#define TALOS_LIB_CONVERSION_TALOSTOSIMULATION_HIGHZMASKS_H

#include "Detail.h"
#include "PrepareTopology.h"
#include "talos/Analysis/SourcePurityAnalysis.h"

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/Twine.h"

#include <cassert>
#include <optional>
#include <string>
#include <utility>

namespace talos::simlowering {

struct HighZNetDriverSpan {
  uint64_t netId = 0;
  sim::Strength strength0 = sim::Strength::Strong;
  sim::Strength strength1 = sim::Strength::Strong;
  std::optional<std::pair<uint64_t, uint64_t>> reachable{};
};

struct HighZNetTopology {
  sim::SimDesignOp design;
  ::llvm::ArrayRef<HighZNetDriverSpan> driverSpans;
};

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
             bool enableVPIWrites);

  bool hasTwoStates() const { return twoStates; }
  bool hasVPIWrites() const { return enableVPIWrites; }
  void setNetTopology(HighZNetTopology netTopology) {
    topology = netTopology;
    cachedDesignHasZ.reset();
  }

  HighZMaskResult analyzeDriver(::mlir::Operation *driver);
  HighZMaskResult analyzeExpression(::mlir::Operation *expression);
  void attachMask(::mlir::Operation *driver, ::mlir::Operation *mask);
  void attachMaskToValue(::mlir::Operation *value, ::mlir::Operation *mask);

private:
  struct LocalMask {
    enum class Kind : uint8_t { NoZ, Opaque, Exact, Fallback };
    Kind kind = Kind::NoZ;
    ::mlir::Operation *mask = nullptr;
    std::string source;
  };

  static ::mlir::Operation *getDriverValue(::mlir::Operation *driver);
  bool designHasZSource();
  bool subtreeHasZSource(::mlir::Operation *root, bool inPattern = false);
  LocalMask getLocalMask(::mlir::Operation *expression);
  HighZMaskResult finalizeLocalMask(LocalMask local);

  ::mlir::Operation *copy(::mlir::Operation *operation);
  ::mlir::Operation *rebuild(::mlir::Operation *shape,
                             ::llvm::ArrayRef<::mlir::Operation *> children);
  ::mlir::Operation *constant(::mlir::Operation *source, ::mlir::Type type,
                              const ::llvm::APInt &value);
  ::mlir::Operation *orZero(::mlir::Operation *mask, ::mlir::Operation *source);

  ir::SVRootSymbolOp semanticRoot;
  const ::llvm::StringMap<::mlir::Operation *> &symbols;
  const ::llvm::StringMap<DescriptorInfo> &descriptors;
  analysis::SourcePurityAnalysis purity;
  bool twoStates = false;
  bool enableVPIWrites = false;

  HighZNetTopology topology;
  ::mlir::Region scratch;
  ::mlir::OpBuilder builder;
  uint64_t created = 0;
  LocalMask placeholderResult;
  std::optional<bool> cachedDesignHasZ;
};

} // namespace talos::simlowering

#endif // TALOS_LIB_CONVERSION_TALOSTOSIMULATION_HIGHZMASKS_H
