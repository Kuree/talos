//===- HighZMasks.h - The high-impedance bits of two-state drivers -*- C++ -*-//
//
// With two states a net or a variable cannot hold z, but the expression that
// drives a net still says which bits it gives as z. Such a bit takes no part
// in the resolution of a net with other drivers (IEEE 1800-2023 6.6.1).
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_LIB_CONVERSION_TALOSTOSIMULATION_HIGHZMASKS_H
#define TALOS_LIB_CONVERSION_TALOSTOSIMULATION_HIGHZMASKS_H

#include "Detail.h"
#include "PrepareTopology.h"
#include "talos/Analysis/SourcePurityAnalysis.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace talos::simlowering {

/// Builds, for a driver whose value can have z bits, a second expression that
/// is 1 in those bits: its mask. A mask has the shape of the value: the same
/// conditions and selects over constants that say which bits are z.
class HighZMasks {
public:
  /// Declares storage of the given type for the mask of a driver.
  using DeclareStorage =
      std::function<uint64_t(::mlir::Operation *driver, ::mlir::Type type)>;

  HighZMasks(ir::SVRootSymbolOp semanticRoot,
             const ::llvm::SmallVectorImpl<::mlir::Operation *> &sourceUnits,
             const ::llvm::StringMap<::mlir::Operation *> &symbols,
             const ::llvm::StringMap<DescriptorInfo> &descriptors,
             const PreparedPortAliases &ports, DeclareStorage declareStorage);

  bool hasTwoStates() const { return twoStates; }

  /// Whether the design has two states and spells a z anywhere.
  bool isNeeded() const { return needed; }

  /// Names the nets that a connection or a switch joins with another net. The
  /// drivers of the other net can also give their bits a value.
  void setJoinedNets(::llvm::DenseSet<uint64_t> nets) {
    joinedNets = std::move(nets);
  }

  /// Whether the value of a continuous assignment, a net declaration or a port
  /// connection can have z bits, also where they cannot be followed.
  bool canBeHighZ(::mlir::Operation *driver);

  /// Has `driver`, which shares its net, evaluate its mask. Warns if some of
  /// its z bits cannot be followed. Returns whether the driver has a mask.
  bool useMask(::mlir::Operation *driver);

  /// Has the drivers of the signals that the used masks read publish their own
  /// masks. Call this once, after the last useMask().
  void finish();

private:
  struct DriverMask {
    ::mlir::Operation *mask = nullptr;
    /// What gives z bits that the mask does not have; empty if nothing does.
    std::string lost;
    bool used = false;
    bool published = false;
    /// While the mask is built.
    bool pending = true;
  };
  /// What is known about a variable of a function at one point of a call.
  struct Local {
    /// Null when not known.
    ::mlir::Operation *value = nullptr;
    /// Null when no bit is z.
    ::mlir::Operation *mask = nullptr;
    /// Whether `mask` is known.
    bool known = false;
  };
  struct Call {
    ir::SVSubroutineSymbolOp function;
    ::llvm::StringMap<Local> locals;
  };
  struct SignalDriver {
    ::mlir::Operation *unit;
    bool whole;
  };

  DriverMask &getDriverMask(::mlir::Operation *driver);
  /// The operation that holds the value of a driver, as the only one of its
  /// place, or null.
  static ::mlir::Operation *getDriverValue(::mlir::Operation *driver);

  // Each of these returns a new operation in the scratch block, or null if no
  // bit is z. `call` is the call that is followed, if any. Bits that are not
  // followed are recorded in `lost`.
  ::mlir::Operation *getMask(::mlir::Operation *expression, Call *call);
  ::mlir::Operation *getCallMask(ir::SVCallExpressionOp expression, Call *call);
  ::mlir::Operation *getSignalMask(::mlir::Operation *reference,
                                   ::mlir::StringRef path);

  /// Follows the statements `work`, the last one first, to the return value.
  /// Returns false if it cannot.
  bool follow(::llvm::SmallVector<::mlir::Operation *> work, Call call,
              ::mlir::Operation *&result);
  /// Follows a statement that does not return.
  bool execute(::mlir::Operation *statement, Call &call);
  bool assign(ir::SVAssignmentExpressionOp assignment, Call &call);
  /// The branches of an if or case statement with their conditions; the last
  /// one has none. A null body does nothing.
  struct Branch {
    ::mlir::Operation *condition;
    ::mlir::Operation *body;
  };
  bool getBranches(::mlir::Operation *statement, Call &call,
                   ::llvm::SmallVectorImpl<Branch> &branches);

  // Building blocks. All new operations are in the scratch block.
  ::mlir::Operation *copy(::mlir::Operation *operation);
  /// A copy of `expression` with the values of the variables of the call in
  /// it, or null if one is not known.
  ::mlir::Operation *evaluate(::mlir::Operation *expression, Call *call);
  ::mlir::Operation *rebuild(::mlir::Operation *shape,
                             ::llvm::ArrayRef<::mlir::Operation *> children);
  template <typename OpTy>
  OpTy create(::mlir::Operation *source, ::mlir::Type type,
              ::llvm::ArrayRef<::mlir::NamedAttribute> attributes,
              ::llvm::ArrayRef<::mlir::Operation *> children);
  ::mlir::Operation *constant(::mlir::Operation *source, ::mlir::Type type,
                              const ::llvm::APInt &value);
  ::mlir::Operation *orZero(::mlir::Operation *mask, ::mlir::Operation *source);
  ::mlir::Operation *select(::mlir::Operation *condition,
                            ::mlir::Operation *yes, ::mlir::Operation *no);
  /// `whole` with its bits [low, low + width) replaced by `part`.
  ::mlir::Operation *insertBits(::mlir::Operation *whole,
                                ::mlir::Operation *part, uint64_t low,
                                uint64_t width);
  ::mlir::Operation *extractBits(::mlir::Operation *whole, uint64_t low,
                                 uint64_t width);

  /// Whether an expression or a function that it calls spells a z.
  bool spellsHighZ(::mlir::Operation *root);
  bool spellsHighZ(::mlir::Operation *root,
                   ::llvm::DenseSet<::mlir::Operation *> &visited);
  void lose(const ::llvm::Twine &source);
  ::mlir::StringRef getNetName(::mlir::StringRef path) const;
  void indexSignals();

  ir::SVRootSymbolOp semanticRoot;
  const ::llvm::SmallVectorImpl<::mlir::Operation *> &sourceUnits;
  const ::llvm::StringMap<::mlir::Operation *> &symbols;
  const ::llvm::StringMap<DescriptorInfo> &descriptors;
  const PreparedPortAliases &ports;
  DeclareStorage declareStorage;
  analysis::SourcePurityAnalysis purity;
  bool twoStates = false;
  bool needed = false;

  /// Owns what is not yet part of the design.
  ::mlir::Region scratch;
  ::mlir::OpBuilder builder;
  uint64_t created = 0;

  ::llvm::MapVector<::mlir::Operation *, unsigned> driverIndices;
  /// Indexed by the number in `driverIndices`; a reference in a mask names a
  /// driver by it until finish().
  ::std::vector<::std::unique_ptr<DriverMask>> masks;
  ::std::string lost;
  /// The mask of the placeholder in the output port that is looked at.
  ::mlir::Operation *placeholderMask = nullptr;
  ::llvm::SmallVector<::mlir::Operation *> activeFunctions;

  bool indexed = false;
  ::llvm::StringMap<::llvm::SmallVector<SignalDriver, 1>> signalDrivers;
  /// Signals that a procedure gives a z, and signals that a force names.
  ::llvm::StringSet<> processHighZ, forced;
  ::llvm::DenseSet<uint64_t> joinedNets;
};

} // namespace talos::simlowering

#endif // TALOS_LIB_CONVERSION_TALOSTOSIMULATION_HIGHZMASKS_H
