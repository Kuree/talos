//===- PrepareTopology.h - Static design topology analysis ------*- C++ -*-===//
//
// Private topology planning interfaces for semantic preparation.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_LIB_CONVERSION_TALOSTOSIMULATION_PREPARETOPOLOGY_H
#define TALOS_LIB_CONVERSION_TALOSTOSIMULATION_PREPARETOPOLOGY_H

#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Talos/TalosOps.h"

#include "PrepareDeclarations.h"

#include "mlir/IR/Operation.h"
#include "mlir/Support/LLVM.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"

#include <variant>

namespace talos::sdf {
struct Table;
}

namespace talos::simlowering {

struct DescriptorInfo {
  enum class Kind { Storage, Net, Driver, Event } kind;
  uint64_t id;
  uint64_t scopeId;
  mlir::Type type;
  sim::NetResolutionKind netKind = sim::NetResolutionKind::Wire;
  sim::VPITypeSemanticsAttr vpiType{};
  mlir::Type rootType{};
  uint64_t viewOffset = 0;
  uint64_t packedViewOffset = 0;
  mlir::SmallVector<int64_t> viewIndices{};
  mlir::Type aggregateViewType{};
  bool delayedNet = false;
  /// Whether the delay of the net is evaluated at run time.
  bool runtimeNetDelay = false;
};

/// Whether a process that depends on the variable or net behind `reference` can
/// wait for all its changes, so that a value read from it holds until then.
bool canWaitForRead(::mlir::Operation *reference,
                    ::mlir::Operation *declaration,
                    const ::llvm::StringMap<DescriptorInfo> &descriptors);

struct StaticStorageView {
  std::string path;
  mlir::Type rootType;
  mlir::Type viewType;
  /// Exact source-semantic type of the selected view. Unlike `viewType`, this
  /// is never normalized and therefore retains integral flavor, typedef and
  /// virtual-interface identity for immutable VPI inventory.
  mlir::Type semanticType;
  mlir::ArrayAttr typedefLayers;
  uint64_t offset = 0;
  uint64_t packedOffset = 0;
  mlir::SmallVector<int64_t> indices;
  mlir::Type aggregateType;
  bool identity = true;
};

struct PreparedPortAliases {
  llvm::StringMap<std::string> aliases;
  llvm::StringMap<StaticStorageView> refViews;
  llvm::StringMap<std::string> interfaceAliases;
  llvm::StringMap<StaticStorageView> interfaceViews;
  llvm::StringSet<> eventCellPaths;
  // The interface members that accesses through virtual interfaces name.
  llvm::StringSet<> virtualMembers;
  llvm::StringSet<> valueInputPorts;
  mlir::SmallVector<ir::SVPortConnectionOp> connections;
  llvm::DenseSet<mlir::Operation *> isolationConnections;
  /// Aliases whose members are not all whole nets of one type. They join
  /// bit by bit through static net connections.
  mlir::SmallVector<ir::SVNetAliasSymbolOp> partialNetAliases;
  /// The names that the other aliases give to one net.
  mlir::SmallVector<std::pair<std::string, std::string>> wholeNetAliases;
};

/// The sole operation in the first block of a semantic inventory region.
mlir::Operation *getSingleRegionRoot(mlir::Region &region);

/// Resolve an input/output port actual to its assignment lvalue.
mlir::Operation *getPortActualLValue(ir::SVPortConnectionOp connection);
/// The operand of an element of an assignment pattern. As a target, a pattern
/// holds an assignment to each operand (IEEE 1800-2023 10.9).
mlir::Operation *getPatternOperand(mlir::Operation *element);
/// The elements [first, first + count) of `pattern` that the constant `select`
/// of it names, or nothing if it names no whole elements.
std::optional<std::pair<unsigned, unsigned>>
getSelectedElements(mlir::Operation *select, mlir::Operation *pattern);

/// IEEE 1800-2023 25.5.4: replace each use of a modport expression port that
/// is not a single storage view by the expression itself, selected through
/// the use's virtual-interface receiver when it has one.
mlir::LogicalResult expandModportExpressions(mlir::ModuleOp module);

/// Analyze ref/interface aliases without materializing target descriptors.
mlir::FailureOr<PreparedPortAliases>
analyzePortAliases(ir::SVRootSymbolOp semanticRoot,
                   const llvm::StringMap<mlir::Operation *> &symbols,
                   const sdf::Table *sdfTable, bool optimizeInputs,
                   bool shareContainers);

/// Alias the input and output ports of a type with a container in it to the
/// variables they connect to, where no process can tell this from a copy.
void shareContainerPorts(ir::SVRootSymbolOp semanticRoot,
                         const llvm::StringMap<mlir::Operation *> &symbols,
                         PreparedPortAliases &result);

/// Whether a semantic symbol uses activation-local automatic storage.
bool isAutomaticLocalSymbol(mlir::Operation *operation);
/// Whether a call of the system task or function `name` changes state, such as
/// that of a random number generator, or has an effect outside the design.
bool isStatefulSystemCall(llvm::StringRef name);

/// Whether a formal belongs to a subroutine with static default lifetime.
bool isStaticFormal(mlir::Operation *operation);

/// The inventory and design passes each own their index for the lifetime
/// of their semantic declarations. Empty entries also cache a negative
/// answer for every local in an ANSI subroutine.
class ScopedMergedFormals {
public:
  ScopedMergedFormals();
  ~ScopedMergedFormals();
  ScopedMergedFormals(const ScopedMergedFormals &) = delete;
  ScopedMergedFormals &operator=(const ScopedMergedFormals &) = delete;

private:
  friend ir::SVFormalArgumentSymbolOp
  getMergedFormalVariable(mlir::Operation *);
  using Formals =
      llvm::DenseMap<mlir::StringAttr, ir::SVFormalArgumentSymbolOp>;
  llvm::DenseMap<mlir::Operation *, Formals> bySubroutine;
  ScopedMergedFormals *previous;
};

/// A non-ANSI subroutine port and the separate data declaration that gives it
/// a type declare one object (IEEE 1800-2023 13.3). Return the formal argument
/// whose `merged_variable_symbol` names `operation`, or null.
ir::SVFormalArgumentSymbolOp
getMergedFormalVariable(mlir::Operation *operation);

/// Whether `op` is the compiler-generated return variable of a static
/// subroutine.
bool isStaticReturnVariable(mlir::Operation *op);

/// Whether an operation is nested inside an executable semantic code unit.
bool isNestedInCodeUnit(mlir::Operation *operation);

using VPIEnumConstantMap =
    llvm::DenseMap<mlir::Operation *, sim::SimVPIEnumConstDeclOp>;

/// Frozen types and imports finalized after exact statement owners exist.
struct PreparedScopedDeclarations {
  struct Typespec {
    mlir::Operation *source;
    mlir::Operation *block;
    mlir::FlatSymbolRefAttr symbol;
    uint64_t id;
    uint64_t scope;
    std::string hierarchy;
    std::string name;
    sim::VPITypeSemanticsAttr type;
    sim::VPITypespecOrigin origin;
    mlir::IntegerAttr sourceIdentity;
  };
  struct EnumConstant {
    mlir::Operation *source;
    uint64_t id;
    uint64_t ordinal;
    mlir::FlatSymbolRefAttr typespec;
    std::string name;
    std::string value;
    sim::FrozenConstantAttr immutableValue;
  };
  using ImportTarget =
      std::variant<sim::VPIObjectRefAttr, sim::SimVPIEnumConstDeclOp>;
  struct Imports {
    // An anchored lexical scope or the source symbol of a procedural block.
    mlir::Operation *owner;
    mlir::SmallVector<ImportTarget, 4> targets;
  };
  mlir::SmallVector<Typespec> typespecs;
  mlir::SmallVector<EnumConstant> constants;
  VPIEnumConstantMap enumConstants;
  mlir::SmallVector<Imports> imports;
};

mlir::LogicalResult
materializeScopedDeclarations(mlir::ModuleOp module, sim::SimDesignOp design,
                              PreparedScopedDeclarations &declarations,
                              mlir::OpBuilder &builder);

struct PreparedConcurrentAssertion {
  ir::SVConcurrentAssertionStatementOp source;
  sim::SimVPIObjectAnchorOp owner;
  mlir::Operation *clock;
};
struct PreparedConcurrentAssertions {
  mlir::SmallVector<PreparedConcurrentAssertion> entries;
  // Expect is a procedural statement, with no concurrent assertion anchor.
  mlir::SmallVector<
      std::pair<ir::SVConcurrentAssertionStatementOp, sim::SimStatementDeclOp>>
      expectStatements;
  mlir::SmallVector<std::pair<ir::SVPropertySymbolOp, sim::SimVPIObjectAnchorOp>>
      propertyDeclarations;
  mlir::SmallVector<std::pair<ir::SVSequenceSymbolOp, sim::SimVPIObjectAnchorOp>>
      sequenceDeclarations;
  mlir::SmallVector<std::pair<ir::SVLetDeclSymbolOp, sim::SimVPIObjectAnchorOp>>
      letDeclarations;
  llvm::DenseMap<mlir::Operation *, sim::VPITypeSemanticsAttr>
      assertionDeclarationTypes;
  llvm::DenseMap<mlir::Operation *, mlir::SmallVector<size_t, 1>> actionsByUnit;
};

/// Materialize design storage/net/event descriptors and resolve all aliases.
mlir::FailureOr<llvm::StringMap<DescriptorInfo>> materializeDesignDescriptors(
    mlir::ModuleOp module, sim::SimDesignOp design,
    ir::SVRootSymbolOp semanticRoot, const PreparedPortAliases &portAliases,
    const PreparedScopeDeclarations &scopes,
    const PreparedClassDeclarations &classes, uint64_t designPrecisionFs,
    bool preserveVPIMethodBindings, bool preserveVPIBoxBindings,
    PreparedScopedDeclarations &scopedDeclarations,
    PreparedConcurrentAssertions &assertions,
    llvm::DenseMap<mlir::Operation *, mlir::FlatSymbolRefAttr>
        &primitiveTerminals,
    mlir::OpBuilder &builder);

} // namespace talos::simlowering

#endif // TALOS_LIB_CONVERSION_TALOSTOSIMULATION_PREPARETOPOLOGY_H
