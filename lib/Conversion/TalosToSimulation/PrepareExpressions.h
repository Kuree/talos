//===- PrepareExpressions.h - Immutable source expression relations -------===//

#ifndef TALOS_LIB_CONVERSION_TALOSTOSIMULATION_PREPAREEXPRESSIONS_H
#define TALOS_LIB_CONVERSION_TALOSTOSIMULATION_PREPAREEXPRESSIONS_H

#include "PrepareTopology.h"
#include "PrepareUnits.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/SymbolTable.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/StringSet.h"
#include <memory>
#include <optional>

namespace talos::simlowering {
struct SpecifyPathOperands {
  mlir::Operation *condition = nullptr;
  mlir::Operation *data = nullptr;
  mlir::SmallVector<mlir::Operation *, 4> terminals;
  mlir::SmallVector<mlir::Operation *, 4> delays;
  size_t inputCount = 0;
};

/// Decode the execution prefix and optional authored reflection terminals.
std::optional<SpecifyPathOperands>
getSpecifyPathOperands(ir::SVTimingPathSymbolOp path);

struct VPIExpressionEndpoint {
  sim::VPIObjectRefAttr reference;
  uint32_t kind;
  sim::VPITypeSemanticsAttr semantic{};
};

/// Storage, net and net-identity declarations by key. A caller that resolves
/// in many code units shares one index while those declarations stay fixed.
struct VPIDeclarationIndex {
  explicit VPIDeclarationIndex(sim::SimDesignOp design);
  llvm::StringMap<sim::SimVPINetIdentityDeclOp> netIdentities;
  llvm::DenseMap<uint64_t, sim::SimStorageDeclOp> storages;
  llvm::DenseMap<uint64_t, sim::SimNetDeclOp> nets;
};

/// Resolve a whole declaration use without replacing a selected, converted,
/// or computed expression with its underlying storage. The source symbol and
/// retained declaration metadata are authoritative, including local variables
/// whose immutable declaration has no design-lifetime value.
class VPIExpressionResolver {
public:
  VPIExpressionResolver(sim::SimDesignOp design,
                        const llvm::StringMap<DescriptorInfo> &descriptors);
  VPIExpressionResolver(sim::SimDesignOp design,
                        const llvm::StringMap<DescriptorInfo> &descriptors,
                        std::shared_ptr<const VPIDeclarationIndex> index);
  std::optional<VPIExpressionEndpoint> resolve(mlir::Operation *expression);
  std::optional<VPIExpressionEndpoint>
  resolveDeclaration(mlir::Operation *source);
  std::optional<VPIExpressionEndpoint>
  resolveNamedEventElement(mlir::Operation *expression);
  void registerLexicalDeclaration(mlir::Operation *source,
                              sim::SimVPIObjectAnchorOp anchor);

private:
  sim::SimDesignOp design;
  mlir::ModuleOp module;
  const llvm::StringMap<DescriptorInfo> &descriptors;
  mlir::SymbolTableCollection symbols;
  std::shared_ptr<const VPIDeclarationIndex> index;
  llvm::DenseMap<mlir::Operation *, VPIExpressionEndpoint> lexicalDeclarations;
  std::optional<llvm::DenseMap<std::pair<mlir::FlatSymbolRefAttr, uint64_t>,
                               sim::SimVPIObjectAnchorOp>>
      namedEventElements;
};

/// Retain an exact expression occurrence in an existing owner's relation slot.
/// Planning is atomic: unsupported syntax returns no endpoint and emits no
/// partial inventory. Declaration leaves keep their canonical identities.
class VPIExpressionMaterializer {
public:
  VPIExpressionMaterializer(sim::SimDesignOp design,
                            const llvm::StringMap<DescriptorInfo> &descriptors,
                            mlir::OpBuilder &builder,
                            const VPIEnumConstantMap *enumConstants = nullptr);
  void registerLexicalDeclaration(mlir::Operation *source,
                              sim::SimVPIObjectAnchorOp anchor);
  mlir::FailureOr<std::optional<VPIExpressionEndpoint>>
  resolve(mlir::Operation *expression, sim::VPIObjectRefAttr owner,
          uint32_t ownerKind, uint64_t scope, uint32_t selector,
          sim::VPIRelationMode mode = sim::VPIRelationMode::Handle,
          uint64_t ordinal = 0, bool sequenceOnly = false,
          mlir::Operation *sequenceClock = nullptr);

  /// Validate every expression before emitting an iterated relation group.
  /// Unsupported labels leave the entire group unavailable, without gaps;
  /// `unavailable` then receives the ordinal of the first one.
  mlir::FailureOr<std::optional<mlir::SmallVector<VPIExpressionEndpoint>>>
  resolveGroup(mlir::ArrayRef<mlir::Operation *> expressions,
               sim::VPIObjectRefAttr owner, uint32_t ownerKind, uint64_t scope,
               uint32_t selector, mlir::ArrayRef<bool> sequenceOnly = {},
               size_t *unavailable = nullptr);

  /// Keep authored delays or limits as one expression or a vpiListOp.
  mlir::FailureOr<std::optional<VPIExpressionEndpoint>>
  resolveDelayList(mlir::Operation *source,
                   mlir::ArrayRef<mlir::Operation *> delays,
                   sim::VPIObjectRefAttr owner, uint32_t ownerKind,
                   uint64_t scope, mlir::Operation *lexicalOwner = nullptr);

private:
  mlir::FailureOr<std::optional<VPIExpressionEndpoint>>
  resolveImpl(mlir::Operation *expression, sim::VPIObjectRefAttr owner,
              uint32_t ownerKind, uint64_t scope, uint32_t selector,
              sim::VPIRelationMode mode, uint64_t ordinal, bool materialize,
              bool sequenceOnly = false,
              mlir::Operation *sequenceClock = nullptr,
              mlir::ArrayRef<mlir::Operation *> pathDelayList = {},
              mlir::Operation *lexicalOwner = nullptr);
  sim::SimDesignOp design;
  VPIExpressionResolver declarations;
  mlir::OpBuilder &builder;
  const VPIEnumConstantMap *enumConstants;
  uint64_t nextID = 0;
  // The expression of the modport port that a value reference names, if any.
  mlir::Operation *getModportPortExpression(mlir::Operation *reference);

  // What a select with `indices` from `base` selects from, with each modport
  // port replaced by its expression (IEEE 1800-2023 25.5.4).
  mlir::Operation *getSelectBase(mlir::Operation *base,
                                 llvm::ArrayRef<mlir::Operation *> indices);

  /// Source declarations referenced by expression leaves; the source tree is
  /// not modified while relations are materialized.
  mlir::SymbolTableCollection sourceSymbols;
  /// Symbol names in the design, including the expressions created so far.
  llvm::StringSet<> designSymbols;
};

/// Materialize exact direct declaration operands after statement and local
/// inventories exist, before source expressions are lowered or optimized.
mlir::LogicalResult materializeProceduralExpressionRelations(
    sim::SimDesignOp design, const PreparedUnits &units,
    const llvm::StringMap<DescriptorInfo> &descriptors,
    const PreparedConcurrentAssertions &assertions, mlir::Block &assertionMetadata,
    mlir::OpBuilder &builder, const VPIEnumConstantMap &enumConstants,
    bool reflectProceduralDelays);

/// Retain authored attributes on exact physical VPI owners.
mlir::LogicalResult materializeVPIAttributes(
    sim::SimDesignOp design, ir::SVRootSymbolOp sourceRoot,
    const PreparedUnits &units,
    const llvm::StringMap<DescriptorInfo> &descriptors, mlir::OpBuilder &builder);
mlir::LogicalResult materializeVPISpecify(
    sim::SimDesignOp design, ir::SVRootSymbolOp sourceRoot,
    const llvm::StringMap<DescriptorInfo> &descriptors,
    mlir::OpBuilder &builder,
    llvm::ArrayRef<std::pair<mlir::Operation *, mlir::Operation *>>
        primitiveDelays,
    uint64_t designPrecisionFs, bool negativeChecksEnabled,
    bool enableVPITimingWrites,
    const llvm::DenseSet<mlir::Operation *> &solvedNegativeCorners);
/// The descriptor path that names the delayed copy of the timing-check signal at
/// `sourcePath`.
std::string getExplicitDelayedSignalPath(llvm::StringRef sourcePath);

/// IEEE 1800-2023 31.9.1: an explicit delayed_reference or delayed_data of a
/// negative timing check carries the delayed copy of its signal. Add a
/// continuous assignment of that copy to each one, marked with the signal it
/// delays, whose delayed copy then needs a name.
mlir::LogicalResult
synthesizeExplicitDelayedDrivers(semantic::SVRootSymbolOp root,
                                 mlir::Builder &builder);

/// IEEE 1800-2023 17.3: give the assertions of a procedural checker instance
/// the clock of their instantiation, ahead of resolveInferredAssertionQueries.
void bindProceduralCheckerClocks(semantic::SVRootSymbolOp root,
                                 mlir::Builder &builder);

/// IEEE 1800-2023 17.3: the static assertions of a procedural checker instance
/// are procedural assertions at its instantiation. Its variables and procedures
/// stay where they are, as they exist at every time step. Runs after
/// synthesizeFreeCheckerVariables, whose assume sets exist at every step too.
void synthesizeProceduralCheckers(semantic::SVRootSymbolOp root,
                                  llvm::StringMap<mlir::Operation *> &symbols,
                                  mlir::Builder &builder);

::mlir::LogicalResult synthesizeCheckerOutputs(
    semantic::SVRootSymbolOp root,
    ::llvm::StringMap<::mlir::Operation *> &symbols,
    ::mlir::Builder &builder);

/// IEEE 1800-2023 17.7.2: give each free variable of a static checker its
/// initial random value, and for each assume set clock event add a process that
/// solves the active variables before the Observed region.
mlir::LogicalResult
synthesizeFreeCheckerVariables(semantic::SVRootSymbolOp root,
                               mlir::Builder &builder);

/// IEEE 1800-2023 16.10, F.6.1: local variables flow out of `T(V).triggered`
/// when it is a maximal Boolean. For a T of fixed length that assigns each
/// output once from design state, what flows out on an end point is `$past` of
/// that state, so `T(V).triggered` becomes `(T.triggered, V = $past(expression,
/// k))` over a T without local variables. Any other form is left to be
/// rejected.
void rewriteTriggeredLocalOutputs(semantic::SVRootSymbolOp root,
                                  mlir::Builder &builder);

/// IEEE 1800-2023 16.13.5, F.6.1: `@(c)(T.matched)` is true at the first tick
/// of c after an end point of T. For each use add a process recording the end
/// points of T and one recording the ticks of c, numbering the use, its records
/// and both processes from zero, and drop the operand so that the use only
/// reads those records.
mlir::LogicalResult synthesizeMatchedTrackers(semantic::SVRootSymbolOp root,
                                              mlir::Builder &builder);

/// IEEE 1800-2023 16.14.7: replace each $inferred_clock and $inferred_disable
/// reached through a concurrent assertion's property with the event from clock
/// flow to that point, or the scope's default disable condition or 1'b0.
mlir::LogicalResult
resolveInferredAssertionQueries(semantic::SVRootSymbolOp root,
                                mlir::Builder &builder);

/// IEEE 1800-2023 13.5.3: a default argument is evaluated in the scope of the
/// subroutine's declaration. A call through a virtual interface selects that
/// scope at run time, so replace each read of an interface member in such a
/// default with a member access through the call's receiver.
mlir::LogicalResult rebindVirtualInterfaceCallDefaults(
    semantic::SVRootSymbolOp root,
    const llvm::StringMap<mlir::Operation *> &symbols, mlir::Builder &builder);

} // namespace talos::simlowering
#endif
