//===- PrepareNetGroups.h - Nets that ports connect -------------*- C++ -*-===//
//
// Two optimizations of ports are correct only while nothing but the value of
// the port is used: an input port as a variable with a continuous assignment
// (IEEE 1800-2023 23.3.3), and one net for both sides of a port (23.3.3.7).
// NetGroups decides per group of connected nets whether they apply.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_LIB_CONVERSION_TALOSTOSIMULATION_PREPARENETGROUPS_H
#define TALOS_LIB_CONVERSION_TALOSTOSIMULATION_PREPARENETGROUPS_H

#include "talos/Dialect/Talos/TalosOps.h"

#include "mlir/Support/LLVM.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/IntEqClasses.h"
#include "llvm/ADT/StringMap.h"

namespace talos::sdf {
struct Table;
}

namespace talos::simlowering {

/// The groups of nets that port connections join, and what each group needs. A
/// process that reads a net gets its value alone, and a port connected to a
/// variable or a computed value is a continuous assignment (IEEE 1800-2023
/// 23.3.3.2), so neither extends a group. Switches and net aliases join nets as
/// well, but both ends of them need a net in any case.
class NetGroups {
public:
  /// `symbols` finds a declaration by the last part of a reference. Without
  /// `valuePorts` no port becomes a variable, and only what must keep the two
  /// sides of a port apart counts.
  NetGroups(const llvm::StringMap<mlir::Operation *> &symbols,
            const sdf::Table *sdfTable, bool valuePorts)
      : symbols(symbols), sdfTable(sdfTable), valuePorts(valuePorts) {}

  /// Records what `op` needs from the nets that it declares or names.
  void visit(mlir::Operation *op);
  void visitMember(mlir::Operation *op, mlir::TypeAttr receiver,
                   mlir::StringAttr member);

  /// Joins the groups after the last visit. `aliases` maps other names to the
  /// objects that they denote.
  void build(mlir::ArrayRef<ir::SVPortConnectionOp> connections,
             const llvm::StringMap<std::string> &aliases,
             const llvm::StringMap<ir::SVNetSymbolOp> &nets);

  /// Whether the ports in the group of the net `path` are nets, for their
  /// strength, their drivers, or a value from elsewhere.
  bool needsNets(mlir::StringRef path) const {
    return getNeed(path) >= Need::Net;
  }
  /// Whether each port in the group of the net `path` is a net of its own.
  bool needsSeparateNets(mlir::StringRef path) const {
    return getNeed(path) >= Need::Separate;
  }

private:
  enum class Need : uint8_t { Value, Net, Separate };
  struct Use {
    mlir::Operation *op;
    Need need;
  };

  Need getNeed(mlir::StringRef path) const;
  unsigned getNode(mlir::StringRef path);
  void require(mlir::Operation *op, Need need) { uses.push_back({op, need}); }
  void requireAll(Need need) { designNeed = std::max(designNeed, need); }
  void visitCall(ir::SVCallExpressionOp call);
  void visitFormat(ir::SVStringLiteralOp literal);
  /// Collects the nodes of all nets that `root` names, and returns whether each
  /// object that it names is known.
  bool collectNames(mlir::Operation *root,
                    mlir::SmallVectorImpl<unsigned> &nodes);
  /// Collects the nodes of the nets whose bits `expression` consists of.
  void collectConnected(mlir::Operation *expression,
                        mlir::SmallVectorImpl<unsigned> &nodes);
  void collectConnection(ir::SVPortConnectionOp connection,
                         mlir::SmallVectorImpl<unsigned> &nodes);
  bool collectUse(mlir::Operation *op, mlir::SmallVectorImpl<unsigned> &nodes);
  bool collectReference(mlir::StringRef path, mlir::Operation *reference,
                        mlir::SmallVectorImpl<unsigned> &nodes);

  const llvm::StringMap<mlir::Operation *> &symbols;
  const sdf::Table *sdfTable;
  const bool valuePorts;
  mlir::SmallVector<Use> uses;
  /// Whether each virtual net member has a matching instance.
  llvm::DenseMap<std::pair<mlir::Attribute, mlir::StringRef>, bool> virtualNets;
  /// What all nets need, for a use whose nets are not known.
  Need designNeed = Need::Value;
  /// Whether $sdf_annotate can change the delays of module paths.
  bool annotatesTiming = false;
  llvm::StringMap<unsigned> nodes;
  llvm::IntEqClasses classes;
  mlir::SmallVector<Need> classNeeds;
};

} // namespace talos::simlowering

#endif // TALOS_LIB_CONVERSION_TALOSTOSIMULATION_PREPARENETGROUPS_H
