//===- PrepareTopology.cpp - Static design topology analysis --------------===//
//
// Resolves semantic port views and aliases before descriptor and net topology
// materialization; materializeDesignDescriptors,
// DesignDescriptorMaterializer::run(), which calls the phases in order
// (DesignDescriptorMaterializer.h lists the files that hold them), and the
// member functions and helpers several of those files call.
//
//===----------------------------------------------------------------------===//

#include "PrepareTopology.h"
#include "DesignDescriptorMaterializer.h"
#include "PrepareStatements.h"
#include "talos/Dialect/UPF/UPFOps.h"
#include "talos/Frontend/UPF.h"

#include "Detail.h"
#include "talos/Dialect/ClassPath.h"
#include "talos/Dialect/Simulation/SimulationVPI.h"
#include "talos/Reflection/DesignReflection.h"

#include "mlir/IR/AttrTypeSubElements.h"
#include "mlir/IR/SymbolTable.h"

#include "llvm/ADT/APInt.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/ADT/StringSwitch.h"
#include "llvm/Support/MathExtras.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <limits>
#include <tuple>

using namespace mlir;

namespace talos::simlowering {

int32_t vpiDriveStrength(semantic::SVDriveStrength strength) {
  switch (strength) {
  case semantic::SVDriveStrength::Supply:
    return 0x80; // vpiSupplyDrive
  case semantic::SVDriveStrength::Strong:
    return 0x40; // vpiStrongDrive
  case semantic::SVDriveStrength::Pull:
    return 0x20; // vpiPullDrive
  case semantic::SVDriveStrength::Weak:
    return 0x08; // vpiWeakDrive
  case semantic::SVDriveStrength::HighZ:
    return 0x01; // vpiHiZ
  }
  llvm_unreachable("unknown SystemVerilog drive strength");
}

FailureOr<StaticStorageView> getStaticStorageView(Operation *expression) {
  StringRef path;
  if (auto named = dyn_cast<semantic::SVNamedValueExpressionOp>(expression))
    path = named.getReferencedPath();
  else if (auto hierarchical =
               dyn_cast<semantic::SVHierarchicalValueExpressionOp>(expression))
    path = hierarchical.getReferencedPath();
  if (!path.empty()) {
    FailureOr<Type> type = getNormalizedSemanticType(expression);
    auto semanticType = expression->getAttrOfType<TypeAttr>("semantic_type");
    if (failed(type) || !semanticType)
      return failure();
    return StaticStorageView{
        path.str(),
        *type,
        *type,
        semanticType.getValue(),
        expression->getAttrOfType<ArrayAttr>(vpiTypedefLayersAttrName),
        0,
        0,
        {},
        *type};
  }

  // This is a speculative alias query, not expression validation. In
  // particular, concatenations and streams may contain legal void-typed
  // zero-width elements which have no independently normalizable storage.
  if (!isa<semantic::SVMemberAccessExpressionOp,
           semantic::SVElementSelectExpressionOp,
           semantic::SVRangeSelectExpressionOp>(expression))
    return failure();
  SmallVector<Operation *> children = getChildren(expression);
  if (children.empty())
    return failure();
  FailureOr<StaticStorageView> base = getStaticStorageView(children.front());
  if (failed(base))
    return failure();
  FailureOr<Type> resultType = getNormalizedSemanticType(expression);
  if (failed(resultType))
    return failure();
  auto resultSemanticType =
      expression->getAttrOfType<TypeAttr>("semantic_type");
  if (!resultSemanticType)
    return failure();
  base->identity = false;

  if (auto member =
          dyn_cast<semantic::SVMemberAccessExpressionOp>(expression)) {
    // A declaration-order subelement cannot be represented after a packed
    // bit view, which may start at bit 0.
    if (base->packedOffset != 0 || base->aggregateType != base->viewType)
      return failure();
    auto ordinal = member->getAttrOfType<IntegerAttr>("field_ordinal");
    if (!ordinal || ordinal.getValue().isNegative())
      return failure();
    // A 2-state member of a 4-state packed aggregate lives in the aggregate's
    // four-state bits and converts on each read and write (IEEE 1800-2023
    // 7.2.1), so a view of the member's own type does not describe it.
    if (sim::getPackedWidth(base->viewType) &&
        sim::containsFourStateLeaf(base->viewType) &&
        !sim::containsFourStateLeaf(*resultType))
      return failure();
    auto subelement = sim::getAggregateProvenanceSubelement(
        base->viewType, ordinal.getValue().getZExtValue());
    if (!subelement || subelement->first > UINT64_MAX - base->offset)
      return failure();
    base->offset += subelement->first;
    base->indices.push_back(ordinal.getValue().getZExtValue());
    base->viewType = *resultType;
    base->semanticType = resultSemanticType.getValue();
    base->typedefLayers =
        expression->getAttrOfType<ArrayAttr>(vpiTypedefLayersAttrName);
    base->aggregateType = *resultType;
    return *base;
  }

  bool element = isa<semantic::SVElementSelectExpressionOp>(expression);
  if (!element && !isa<semantic::SVRangeSelectExpressionOp>(expression))
    return failure();
  if (children.size() < 2)
    return failure();
  // Any constant expression may be an index, such as a literal, a parameter or
  // a genvar (IEEE 1800-2023 11.2.1).
  auto constantIndex = [](Operation *index) -> std::optional<int64_t> {
    std::optional<StringRef> spelling = getConstantSpelling(index);
    if (!spelling)
      return std::nullopt;
    FailureOr<ParsedConstant> parsed =
        parseSVInteger(*spelling, 64, getSemanticLocation(index));
    if (failed(parsed) || !parsed->unknown.isZero())
      return std::nullopt;
    return parsed->value.getSExtValue();
  };
  std::optional<int64_t> firstIndex = constantIndex(children[1]);
  if (!firstIndex)
    return failure();
  int64_t first = *firstIndex;
  auto semanticType =
      children.front()->getAttrOfType<TypeAttr>("semantic_type");
  if (!semanticType)
    return failure();

  if (auto unpacked = dyn_cast<semantic::RangedUnpackedArrayType>(
          semanticType.getValue())) {
    if (!element || base->packedOffset != 0)
      return failure();
    llvm::APInt left(65, static_cast<uint64_t>(unpacked.getLeft()), true);
    llvm::APInt selected(65, static_cast<uint64_t>(first), true);
    llvm::APInt ordinal = unpacked.getLeft() >= unpacked.getRight()
                              ? left - selected
                              : selected - left;
    if (ordinal.isNegative() ||
        ordinal.ugt(llvm::APInt(65, std::numeric_limits<unsigned>::max())))
      return failure();
    auto subelement = sim::getAggregateProvenanceSubelement(
        base->viewType, static_cast<unsigned>(ordinal.getZExtValue()));
    if (!subelement || subelement->first > UINT64_MAX - base->offset)
      return failure();
    base->offset += subelement->first;
    base->indices.push_back(static_cast<unsigned>(ordinal.getZExtValue()));
    base->viewType = *resultType;
    base->semanticType = resultSemanticType.getValue();
    base->typedefLayers =
        expression->getAttrOfType<ArrayAttr>(vpiTypedefLayersAttrName);
    base->aggregateType = *resultType;
    return *base;
  }

  // The offsets of a packed select count bits: an element of a packed array has
  // as many as its type, and an indexed part-select names its first index and
  // the number of its elements (IEEE 1800-2023 7.4.6, 11.5.1).
  int64_t right;
  bool descending;
  if (auto integral =
          dyn_cast<semantic::IntegralType>(semanticType.getValue())) {
    right = integral.getRight();
    descending = integral.getLeft() >= integral.getRight();
  } else if (auto packed = dyn_cast<semantic::RangedPackedArrayType>(
                 semanticType.getValue())) {
    right = packed.getRight();
    descending = packed.getLeft() >= packed.getRight();
  } else {
    return failure();
  }
  int64_t second = first;
  uint64_t count = 1;
  if (!element) {
    if (children.size() < 3)
      return failure();
    std::optional<int64_t> bound = constantIndex(children[2]);
    if (!bound)
      return failure();
    second = *bound;
    semantic::SVRangeSelectionKind kind =
        cast<semantic::SVRangeSelectExpressionOp>(expression)
            .getSelectionKind();
    if (kind != semantic::SVRangeSelectionKind::Simple) {
      bool up = kind == semantic::SVRangeSelectionKind::IndexedUp;
      if (second <= 0 || (up ? llvm::AddOverflow(first, second - 1, second)
                             : llvm::SubOverflow(first, second - 1, second)))
        return failure();
    }
    count = llvm::AbsoluteDifference(first, second);
    if (count == UINT64_MAX)
      return failure();
    ++count;
  }
  auto physical = [&](int64_t index) -> std::optional<uint64_t> {
    llvm::APInt selected(65, static_cast<uint64_t>(index), true);
    llvm::APInt boundary(65, static_cast<uint64_t>(right), true);
    llvm::APInt offset = descending ? selected - boundary : boundary - selected;
    if (offset.isNegative() || offset.getActiveBits() > 64)
      return std::nullopt;
    return offset.getZExtValue();
  };
  std::optional<uint64_t> low = physical(first), other = physical(second);
  std::optional<unsigned> width = sim::getPackedWidth(*resultType);
  std::optional<unsigned> baseWidth = sim::getPackedWidth(base->viewType);
  if (!low || !other || !width || !baseWidth || *width % count != 0)
    return failure();
  // A select that is partly out of range has no storage for some of its bits.
  low = std::min(*low, *other);
  uint64_t stride = *width / count;
  if (*width > *baseWidth || *low > (*baseWidth - *width) / stride)
    return failure();
  *low *= stride;
  if (*low > UINT64_MAX - base->offset ||
      *low > UINT64_MAX - base->packedOffset)
    return failure();
  base->offset += *low;
  base->packedOffset += *low;
  base->viewType = *resultType;
  base->semanticType = resultSemanticType.getValue();
  base->typedefLayers =
      expression->getAttrOfType<ArrayAttr>(vpiTypedefLayersAttrName);
  return *base;
}

Operation *getSingleRegionRoot(Region &region) {
  if (region.empty() || region.front().empty())
    return nullptr;
  return &region.front().front();
}

Operation *getPortActualLValue(semantic::SVPortConnectionOp connection) {
  Operation *actual = getSingleRegionRoot(connection.getActual());
  auto assignment =
      dyn_cast_or_null<semantic::SVAssignmentExpressionOp>(actual);
  if (!assignment)
    return actual;
  SmallVector<Operation *> children = getChildren(assignment);
  if (children.size() != 2)
    return actual;
  Operation *placeholder = children[1];
  bool strippedConversion = false;
  while (isa<semantic::SVConversionExpressionOp>(placeholder)) {
    strippedConversion = true;
    SmallVector<Operation *> converted = getChildren(placeholder);
    if (converted.size() != 1)
      return actual;
    placeholder = converted.front();
  }
  if (isa<semantic::SVEmptyArgumentExpressionOp>(placeholder) &&
      (!strippedConversion ||
       connection.getDirection() == semantic::SVArgumentDirection::InOut))
    return children.front();
  return actual;
}

/// Whether `expression` is a parameter or selects from one. It then has a value
/// and no storage that an alias could name. `findSymbol` finds a symbol by the
/// last part of a reference.
static bool
readsParameter(Operation *expression,
               llvm::function_ref<Operation *(StringAttr)> findSymbol) {
  while (isa<semantic::SVElementSelectExpressionOp,
             semantic::SVRangeSelectExpressionOp,
             semantic::SVMemberAccessExpressionOp>(expression)) {
    SmallVector<Operation *> children = getChildren(expression);
    if (children.empty())
      return false;
    expression = children.front();
  }
  auto reference =
      expression->getAttrOfType<SymbolRefAttr>("referenced_symbol");
  return reference && isa_and_present<semantic::SVParameterSymbolOp>(
                          findSymbol(reference.getLeafReference()));
}

/// Attributes that give the place of an expression in the source.
static constexpr StringRef sourceAttributes[] = {
    "source_range", "original_source_range", "source_file", "source_end_line",
    "source_end_column"};

/// Whether reading `expression` only reads variables, nets and constants with
/// a packed value, so that it can be left out.
static bool readsOnlyPackedValues(Operation *expression) {
  return !expression
              ->walk<WalkOrder::PreOrder>([](Operation *node) {
                if (getConstantSpelling(node))
                  return WalkResult::skip();
                if (isa<semantic::SVMemberAccessExpressionOp,
                        semantic::SVElementSelectExpressionOp,
                        semantic::SVRangeSelectExpressionOp>(node)) {
                  // A virtual interface can be null; its caller looks at that.
                  // An object can be null and a container can lack the element.
                  if (node->hasAttr("virtual_interface_modport"))
                    return WalkResult::skip();
                  FailureOr<Type> source =
                      queryNormalizedSemanticType(getChildren(node).front());
                  return succeeded(source) && hasFixedBitLayout(*source)
                             ? WalkResult::advance()
                             : WalkResult::interrupt();
                }
                return isa<semantic::SVNamedValueExpressionOp,
                           semantic::SVHierarchicalValueExpressionOp,
                           semantic::SVConcatenationExpressionOp,
                           semantic::SVReplicationExpressionOp,
                           semantic::SVConversionExpressionOp,
                           semantic::SVIntegerLiteralOp,
                           semantic::SVUnbasedUnsizedIntegerLiteralOp>(node)
                           ? WalkResult::advance()
                           : WalkResult::interrupt();
              })
              .wasInterrupted();
}

namespace {
/// The operands of a concatenation that a constant select reads or writes.
struct SelectedOperands {
  struct Operand {
    Operation *expression;
    /// The declared bounds of the part to select from `expression`, if it is
    /// not taken whole.
    std::optional<std::pair<int64_t, int64_t>> bounds;
  };
  /// From the most significant one.
  SmallVector<Operand> operands;
  uint64_t width = 0;
  /// The first selected bit within `operands`.
  uint64_t low = 0;
};
} // namespace

/// Adds the operands of `expression` that hold its bits [low, low + width).
/// Fails if that would leave out an operand with a side effect.
static LogicalResult collectSelectedOperands(Operation *expression,
                                             uint64_t low, uint64_t width,
                                             SelectedOperands &selected) {
  auto widthOf = [](Operation *node) -> std::optional<uint64_t> {
    auto type = node->getAttrOfType<TypeAttr>("semantic_type");
    if (!type)
      return std::nullopt;
    // A replication with the count zero (IEEE 1800-2023 11.4.12.1).
    if (isa<semantic::VoidType>(type.getValue()))
      return 0;
    FailureOr<Type> normalized = queryNormalizedSemanticType(node);
    if (failed(normalized))
      return std::nullopt;
    return sim::getPackedWidth(*normalized);
  };
  std::optional<uint64_t> total = widthOf(expression);
  if (!total || low + width > *total)
    return failure();
  SmallVector<Operation *> children = getChildren(expression);

  if (isa<semantic::SVConcatenationExpressionOp>(expression)) {
    uint64_t base = *total;
    for (Operation *child : children) {
      std::optional<uint64_t> childWidth = widthOf(child);
      if (!childWidth || *childWidth > base)
        return failure();
      base -= *childWidth;
      uint64_t first = std::max(low, base);
      uint64_t end = std::min(low + width, base + *childWidth);
      if (first >= end) {
        if (!readsOnlyPackedValues(child))
          return failure();
      } else if (failed(collectSelectedOperands(child, first - base,
                                                end - first, selected))) {
        return failure();
      }
    }
    return success(base == 0);
  }
  // A select within one copy of a replication reads the operand of it.
  if (isa<semantic::SVReplicationExpressionOp>(expression) &&
      children.size() == 2) {
    std::optional<uint64_t> copy = widthOf(children[1]);
    if (copy && *copy && low / *copy == (low + width - 1) / *copy)
      return collectSelectedOperands(children[1], low % *copy, width, selected);
  }

  if (width != *total) {
    // A part of a vector, or of a constant part-select of a vector, is a
    // part-select of that vector.
    Operation *vector = expression;
    uint64_t offset = low;
    if (isa<semantic::SVRangeSelectExpressionOp>(expression))
      if (auto window = getStaticSelectWindow(expression)) {
        vector = children.front();
        offset += window->first;
      }
    auto type = vector->getAttrOfType<TypeAttr>("semantic_type");
    auto layout = getSemanticSelectionLayout(type.getValue());
    if (layout && layout->elementWidth == 1 && !getConstantSpelling(vector) &&
        isa<semantic::SVNamedValueExpressionOp,
            semantic::SVHierarchicalValueExpressionOp,
            semantic::SVMemberAccessExpressionOp,
            semantic::SVElementSelectExpressionOp>(vector)) {
      int64_t step = layout->left >= layout->right ? 1 : -1;
      int64_t right = layout->right + step * static_cast<int64_t>(offset);
      int64_t left = right + step * static_cast<int64_t>(width - 1);
      if (llvm::isInt<32>(left) && llvm::isInt<32>(right)) {
        selected.operands.push_back({vector, std::pair{left, right}});
        selected.width += width;
        selected.low = 0;
        return success();
      }
    }
  }
  selected.operands.push_back({expression, std::nullopt});
  selected.width += *total;
  selected.low = low;
  return success();
}

/// IEEE 1800-2023 9.2.2.2.1, 11.5.3, 25.5.4: a constant select of a modport
/// expression that is a concatenation names only the operands that hold the
/// selected bits. Takes the other operands out of `concatenation`, so that a
/// process that reads the select does not wait for them. Each operand that
/// stays is evaluated once, as before. An operand that is not a vector of bits
/// stays whole, and so do the operands of a replication if the select spans
/// copies.
static void narrowSelectedConcatenation(Operation *concatenation,
                                        bool throughVirtualInterface,
                                        SemanticOpFactory &factory) {
  Operation *select = concatenation->getParentOp();
  if (getChildren(select).front() != concatenation)
    return;
  auto window = getStaticSelectWindow(select);
  FailureOr<Type> type = queryNormalizedSemanticType(concatenation);
  SelectedOperands selected;
  if (!window || failed(type) ||
      (isa<semantic::SVElementSelectExpressionOp>(select) &&
       window->second != 1) ||
      failed(collectSelectedOperands(concatenation, window->first,
                                     window->second, selected)) ||
      selected.width == sim::getPackedWidth(*type))
    return;
  // One access has to stay to find a null virtual interface.
  if (throughVirtualInterface &&
      llvm::none_of(selected.operands, [](const auto &operand) {
        return operand.expression
            ->walk([](semantic::SVMemberAccessExpressionOp access) {
              return access->hasAttr("virtual_interface_modport")
                         ? WalkResult::interrupt()
                         : WalkResult::advance();
            })
            .wasInterrupted();
      }))
    return;

  MLIRContext *context = select->getContext();
  OpBuilder builder(select);
  auto create = [&](StringRef name, Type semanticType, bool isSigned,
                    ArrayRef<NamedAttribute> extra) {
    SmallVector<NamedAttribute> attributes(extra);
    attributes.push_back(
        builder.getNamedAttr("semantic_type", TypeAttr::get(semanticType)));
    attributes.push_back(
        builder.getNamedAttr("is_signed", builder.getBoolAttr(isSigned)));
    for (StringRef attribute : sourceAttributes)
      if (Attribute value = select->getAttr(attribute))
        attributes.push_back(builder.getNamedAttr(attribute, value));
    return factory.create(builder, select->getLoc(), name, attributes);
  };
  auto vectorType = [&](Type normalized, int64_t left, int64_t right) {
    bool fourState = sim::containsFourStateLeaf(normalized);
    Type bit = semantic::IntegralType::get(
        context, 1, /*isSigned=*/false, fourState, 0, 0,
        fourState ? semantic::SVIntegralFlavor::Logic
                  : semantic::SVIntegralFlavor::Bit);
    return semantic::RangedPackedArrayType::get(context, bit, left, right);
  };
  auto createIndex = [&](int64_t value) {
    Type type = semantic::IntegralType::get(context, 32, /*isSigned=*/true,
                                            /*isFourState=*/false, 31, 0,
                                            semantic::SVIntegralFlavor::Int);
    create(semantic::SVIntegerLiteralOp::getOperationName(), type,
           /*isSigned=*/true,
           {builder.getNamedAttr("constant_value",
                                 builder.getStringAttr(Twine(value))),
            builder.getNamedAttr("is_declared_unsized",
                                 builder.getBoolAttr(true))});
  };
  auto simple = semantic::SVRangeSelectionKindAttr::get(
      context, semantic::SVRangeSelectionKind::Simple);

  Operation *narrowed =
      create(semantic::SVConcatenationExpressionOp::getOperationName(),
             vectorType(*type, selected.width - 1, 0), /*isSigned=*/false, {});
  Block *operands = &narrowed->getRegion(0).front();
  for (auto [expression, bounds] : selected.operands) {
    builder.setInsertionPointToEnd(operands);
    if (!bounds) {
      expression->moveBefore(operands, operands->end());
      continue;
    }
    Type source = *queryNormalizedSemanticType(expression);
    Operation *part = create(
        semantic::SVRangeSelectExpressionOp::getOperationName(),
        vectorType(source, bounds->first, bounds->second),
        /*isSigned=*/false, {builder.getNamedAttr("selection_kind", simple)});
    Block *body = &part->getRegion(0).front();
    expression->moveBefore(body, body->end());
    builder.setInsertionPointToEnd(body);
    createIndex(bounds->first);
    createIndex(bounds->second);
  }

  // The select now names the same bits of the narrower concatenation.
  Block *body = concatenation->getBlock();
  while (!body->empty())
    body->back().erase();
  narrowed->moveBefore(body, body->end());
  builder.setInsertionPointToEnd(body);
  if (auto range = dyn_cast<semantic::SVRangeSelectExpressionOp>(select)) {
    range.setSelectionKindAttr(simple);
    createIndex(selected.low + window->second - 1);
  }
  createIndex(selected.low);
}

LogicalResult expandModportExpressions(ModuleOp module) {
  // IEEE 1800-2023 25.5.4: a modport expression names an expression of the
  // interface's items, and a use through an interface port or a virtual
  // interface denotes that expression in the selected instance. Through an
  // interface port a single storage view becomes an alias. Any other
  // expression, such as a concatenation, is expanded at each use so reads and
  // writes reach every item it spans, and through a virtual interface every
  // expression is: the ports have a name space of their own, so that the
  // interface can have another item with the name of the port.
  llvm::DenseMap<StringAttr, semantic::SVModportPortSymbolOp> expressionPorts,
      viewPorts;
  llvm::DenseMap<StringAttr, Operation *> symbols;
  SmallVector<semantic::SVModportPortSymbolOp> ports;
  module.walk([&](Operation *operation) {
    if (auto name = operation->getAttrOfType<StringAttr>(
            SymbolTable::getSymbolAttrName()))
      symbols[name] = operation;
    if (auto port = dyn_cast<semantic::SVModportPortSymbolOp>(operation);
        port && getSingleRegionRoot(port.getBody()))
      ports.push_back(port);
  });
  auto referencedSymbol = [&](Operation *operation) -> Operation * {
    auto reference =
        operation->getAttrOfType<SymbolRefAttr>("referenced_symbol");
    return reference ? symbols.lookup(reference.getLeafReference()) : nullptr;
  };
  for (semantic::SVModportPortSymbolOp port : ports) {
    Operation *expression = getSingleRegionRoot(port.getBody());
    bool isView = succeeded(getStaticStorageView(expression)) &&
                  !readsParameter(expression, [&](StringAttr name) {
                    return symbols.lookup(name);
                  });
    (isView ? viewPorts : expressionPorts)[port.getSymNameAttr()] = port;
  }
  if (expressionPorts.empty() && viewPorts.empty())
    return success();
  auto referencedPort = [&](Operation *operation) {
    auto reference =
        operation->getAttrOfType<SymbolRefAttr>("referenced_symbol");
    if (!reference)
      return semantic::SVModportPortSymbolOp{};
    StringAttr leaf = reference.getLeafReference();
    if (auto port = expressionPorts.lookup(leaf))
      return port;
    return isa<semantic::SVMemberAccessExpressionOp>(operation)
               ? viewPorts.lookup(leaf)
               : semantic::SVModportPortSymbolOp{};
  };
  SmallVector<Operation *> uses;
  module.walk([&](Operation *operation) {
    if (isa<semantic::SVNamedValueExpressionOp,
            semantic::SVHierarchicalValueExpressionOp,
            semantic::SVMemberAccessExpressionOp>(operation) &&
        !operation->getParentOfType<semantic::SVModportPortSymbolOp>() &&
        referencedPort(operation))
      uses.push_back(operation);
  });

  SemanticOpFactory factory(module);
  for (Operation *use : uses) {
    semantic::SVModportPortSymbolOp port = referencedPort(use);
    Operation *interfaceBody = port->getParentOp()->getParentOp();
    OpBuilder builder(use);
    Operation *expanded = builder.clone(*getSingleRegionRoot(port.getBody()));
    factory.renumber(expanded);
    // Messages name the place of the use, not that of the modport.
    expanded->walk([&](Operation *nested) {
      nested->setLoc(use->getLoc());
      for (StringRef attribute : sourceAttributes)
        if (Attribute value = use->getAttr(attribute))
          nested->setAttr(attribute, value);
    });
    // Through a virtual interface the expression names the items of the
    // interface definition; each is selected from the same receiver.
    auto member = dyn_cast<semantic::SVMemberAccessExpressionOp>(use);
    SmallVector<Operation *> receiverChildren =
        member ? getChildren(member) : SmallVector<Operation *>{};
    if (member && receiverChildren.size() != 1)
      return use->emitError("virtual interface modport expression access has "
                            "no single receiver");
    SmallVector<Operation *> items;
    if (member)
      expanded->walk([&](Operation *nested) {
        if (isa<semantic::SVNamedValueExpressionOp,
                semantic::SVHierarchicalValueExpressionOp>(nested))
          items.push_back(nested);
      });
    for (Operation *item : items) {
      Operation *symbol = referencedSymbol(item);
      // A parameter is the same in every instance that the handle can hold.
      if (!symbol || !interfaceBody->isProperAncestor(symbol) ||
          isa<semantic::SVParameterSymbolOp, semantic::SVEnumValueSymbolOp>(
              symbol))
        continue;
      auto name = symbol->getAttrOfType<StringAttr>("name");
      if (symbol->getParentOp() != interfaceBody || !name)
        return use->emitError("virtual interface modport expression may only "
                              "name items declared directly in the interface");
      OpBuilder itemBuilder(item);
      SmallVector<NamedAttribute> attributes{itemBuilder.getNamedAttr(
          "member_name",
          itemBuilder.getStringAttr(getInstanceMemberPath(symbol)))};
      for (StringRef attribute : {"is_signed", "referenced_path",
                                  "referenced_symbol", "semantic_type"})
        if (Attribute value = item->getAttr(attribute))
          attributes.push_back(itemBuilder.getNamedAttr(attribute, value));
      for (StringRef attribute : sourceAttributes)
        if (Attribute value = item->getAttr(attribute))
          attributes.push_back(itemBuilder.getNamedAttr(attribute, value));
      // The modport, which the handle has to select, and the direction hold for
      // each item of the expression.
      for (StringRef attribute :
           {"virtual_interface_access_direction", "virtual_interface_modport"})
        if (Attribute value = member->getAttr(attribute))
          attributes.push_back(itemBuilder.getNamedAttr(attribute, value));
      Operation *access = factory.create(
          itemBuilder, item->getLoc(),
          semantic::SVMemberAccessExpressionOp::getOperationName(), attributes);
      OpBuilder receiverBuilder =
          OpBuilder::atBlockEnd(&access->getRegion(0).front());
      factory.renumber(receiverBuilder.clone(*receiverChildren.front()));
      item->erase();
    }
    Operation *select = expanded->getParentOp();
    use->erase();
    if (!isa<semantic::SVConcatenationExpressionOp,
             semantic::SVReplicationExpressionOp>(expanded) ||
        !isa<semantic::SVElementSelectExpressionOp,
             semantic::SVRangeSelectExpressionOp>(select))
      continue;
    // The select gets new bounds. Keep it if the old ones hold a port that is
    // not yet expanded, as in $bits(port).
    if (select
            ->walk([&](Operation *nested) {
              return referencedPort(nested) ? WalkResult::interrupt()
                                            : WalkResult::advance();
            })
            .wasInterrupted())
      continue;
    // A bound can name a parameter.
    for (Operation *bound : getChildren(select))
      if (!getConstantSpelling(bound))
        if (Operation *symbol = referencedSymbol(bound);
            isa_and_nonnull<semantic::SVParameterSymbolOp,
                            semantic::SVEnumValueSymbolOp,
                            semantic::SVSpecparamSymbolOp>(symbol))
          copyConstantSymbolValue(bound, symbol);
    narrowSelectedConcatenation(expanded, member != nullptr, factory);
  }
  return success();
}

// Only value observations can be implemented by an ordinary continuous
// assignment to private storage (IEEE 1800-2023 23.3.3). Unknown system
// tasks may inspect a net or the surrounding hierarchy. Keep their nets.
static bool systemCallObservesNets(semantic::SVCallExpressionOp call) {
  StringRef name = call.getCalleeName();
  if (!call.getIsSystemCall() || !name.starts_with("$"))
    return false;
  if (name == "$sformat" || name == "$sformatf") {
    auto args = getChildren(call);
    unsigned format = name == "$sformat" ? 1 : 0;
    if (format >= args.size() ||
        !isa<semantic::SVStringLiteralOp>(args[format]))
      return true;
  }
  return !llvm::StringSwitch<bool>(name)
              .Cases({"$bits", "$clog2", "$high", "$low", "$left", "$right",
                      "$size", "$signed", "$unsigned", "$isunknown", "$onehot",
                      "$onehot0", "$countones", "$past", "$stable", "$rose",
                      "$fell"},
                     true)
              .Cases({"$display", "$write", "$fdisplay", "$fwrite", "$sformat",
                      "$sformatf", "$fatal", "$error", "$warning", "$info"},
                     true)
              .Cases({"$time", "$stime", "$realtime", "$timeformat", "$finish",
                      "$stop", "$fopen", "$fclose", "$feof", "$fflush",
                      "$fscanf", "$sscanf", "$readmemh", "$readmemb",
                      "$urandom", "$system", "$test$plusargs",
                      "$value$plusargs"},
                     true)
              .Default(false);
}

static bool requiresResolvedNets(Operation *op) {
  if (auto call = dyn_cast<semantic::SVCallExpressionOp>(op))
    return systemCallObservesNets(call);
  if (auto literal = dyn_cast<semantic::SVStringLiteralOp>(op)) {
    // IEEE 1800-2023 21.2.1.4: %v displays a signal's resolved strength.
    StringRef format = literal.getConstantValue();
    for (size_t pos; (pos = format.find('%')) != StringRef::npos;) {
      format = format.drop_front(pos + 1);
      if (!format.consume_front("%") &&
          format.ltrim("-+0123456789. ").starts_with_insensitive("v"))
        return true;
    }
  }
  if (auto net = dyn_cast<semantic::SVNetSymbolOp>(op))
    return net.getNetKind() != semantic::SVNetKind::Wire || net.getDelayFs() ||
           net.getUnsupportedDelay() || getRuntimeNetDelay(net) ||
           net.getDriveStrength0() ||
           net.getDriveStrength1();
  if (auto assign = dyn_cast<semantic::SVContinuousAssignSymbolOp>(op))
    return assign.getDriveStrength0() || assign.getDriveStrength1();
  if (auto port = dyn_cast<semantic::SVPortConnectionOp>(op);
      port && port.getIsNet() && !isCompileTimeOnlyInstanceMember(port)) {
    // A port driven from inside its instance can drive its parent and
    // siblings too. Preserve the connected network in that case.
    return port.getDriveStrength0() || port.getDriveStrength1() ||
           (port.getDirection() != semantic::SVArgumentDirection::Out &&
            (port.getDirection() != semantic::SVArgumentDirection::In ||
             !port->hasAttr("driven_only_by_input_port")));
  }
  return isa<
      semantic::SVNetAliasSymbolOp, semantic::SVPrimitiveInstanceSymbolOp,
      semantic::SVProceduralAssignStatementOp,
      semantic::SVProceduralDeassignStatementOp, semantic::SVTimingPathSymbolOp,
      semantic::SVSystemTimingCheckSymbolOp>(op);
}

static bool supportsInputNetStorage(Type type) {
  while (auto array = dyn_cast<sim::UnpackedArrayType>(type))
    type = array.getElementType();
  return bool(sim::getPackedScalarType(type));
}

FailureOr<PreparedPortAliases>
analyzePortAliases(semantic::SVRootSymbolOp semanticRoot,
                   const llvm::StringMap<Operation *> &symbols,
                   bool optimizeInputs, bool shareContainers) {
  PreparedPortAliases result;
  bool invalid = false;

  // IEEE 1800-2017 6.17 and 15.5.5 make event variables assignable handles.
  // Inventory the events that require cells during the existing topology
  // walk. Stable direct event input ports can then share their actual's
  // descriptor without a time-zero propagation process. Mutable actuals or
  // formals retain cell-backed input propagation.
  struct EventInputCandidate {
    semantic::SVPortConnectionOp connection;
    std::string internal;
    std::optional<StaticStorageView> actual;
  };
  SmallVector<EventInputCandidate> eventInputs;
  // Input and output ports of an aggregate type with events in it.
  SmallVector<EventInputCandidate> eventAggregateInputs, eventAggregateOutputs;
  llvm::StringMap<semantic::SVNetSymbolOp> nets;
  bool hasAnnotatedTimingOrSwitches = false;
  // Index constructor ref positions once per declaration. Repeated creates
  // must not rescan a covergroup's body or all of its formal descriptors.
  llvm::DenseMap<Type, SmallVector<unsigned>> covergroupEventRefs;
  semanticRoot->walk([&](semantic::SVCovergroupTypeOp group) {
    unsigned ordinal = 0;
    for (Operation *child : getChildren(group)) {
      auto formal = dyn_cast<semantic::SVFormalArgumentSymbolOp>(child);
      if (!formal || formal.getIsCoverageSampleFormal().value_or(false))
        continue;
      auto type = formal->getAttrOfType<TypeAttr>("semantic_type");
      if (formal.getDirection() == semantic::SVArgumentDirection::Ref && type &&
          isa<semantic::EventType>(type.getValue()))
        covergroupEventRefs[group.getSemanticType()].push_back(ordinal);
      ++ordinal;
    }
  });
  llvm::DenseSet<Operation *> collectedEventCellReferences;
  auto collectEventCellReferences = [&](Operation *root) {
    root->walk<WalkOrder::PreOrder>([&](Operation *nested) -> WalkResult {
      // Nested lvalues and calls can ask for the same subtree. Visit each
      // node once across the complete inventory to keep this walk linear.
      if (!collectedEventCellReferences.insert(nested).second)
        return WalkResult::skip();
      auto type = nested->getAttrOfType<TypeAttr>("semantic_type");
      if (!type || !isa<semantic::EventType>(type.getValue()))
        return WalkResult::advance();
      StringRef path;
      if (auto named = dyn_cast<semantic::SVNamedValueExpressionOp>(nested))
        path = named.getReferencedPath();
      else if (auto hierarchical =
                   dyn_cast<semantic::SVHierarchicalValueExpressionOp>(nested))
        path = hierarchical.getReferencedPath();
      else if (auto member =
                   dyn_cast<semantic::SVMemberAccessExpressionOp>(nested))
        path = member.getReferencedPath();
      if (!path.empty())
        result.eventCellPaths.insert(path);
      return WalkResult::advance();
    });
  };

  // IEEE 1800-2023 10.11 net aliases are static topology, not executable
  // connectivity.  Collapse direct whole-net aliases onto one descriptor so
  // drivers, readers, and observers all use the same resolved net without
  // adding any runtime propagation work. Any other alias shares bits, which
  // net topology joins like a collapsed port.
  llvm::StringMap<std::string> netAliasParents;
  auto findNetAlias = [&](StringRef path) -> std::string {
    SmallVector<std::string> chain;
    std::string current = path.str();
    while (true) {
      auto [it, inserted] = netAliasParents.try_emplace(current, current);
      if (inserted || it->second == current)
        break;
      chain.push_back(current);
      current = it->second;
    }
    for (StringRef member : chain)
      netAliasParents[member] = current;
    return current;
  };
  auto uniteNetAliases = [&](StringRef lhs, StringRef rhs) {
    std::string lhsRoot = findNetAlias(lhs);
    std::string rhsRoot = findNetAlias(rhs);
    if (lhsRoot == rhsRoot)
      return false;
    netAliasParents[rhsRoot] = lhsRoot;
    return true;
  };
  auto recordNetAlias = [&](semantic::SVNetAliasSymbolOp alias) {
    SmallVector<Operation *> expressions = getChildren(alias);
    if (expressions.size() < 2)
      return;
    SmallVector<std::string> paths;
    for (Operation *expression : expressions) {
      FailureOr<StaticStorageView> view = getStaticStorageView(expression);
      if (failed(view) || !view->identity || view->offset != 0 ||
          view->packedOffset != 0 || !view->indices.empty() ||
          view->rootType != view->viewType) {
        result.partialNetAliases.push_back(alias);
        return;
      }
      paths.push_back(view->path);
    }
    for (StringRef path : ArrayRef<std::string>(paths).drop_front())
      uniteNetAliases(paths.front(), path);
  };

  // A virtual interface selects the event of the instance it holds when the
  // access runs (IEEE 1800-2023 25.9), so such events live in cells.
  llvm::StringSet<> virtualEventMembers;
  llvm::StringSet<> &virtualMembers = result.virtualMembers;
  SmallVector<Operation *> interfaceEvents;

  // Fold alias, port, and event-cell collection into one semantic-tree walk.
  semanticRoot->walk([&](Operation *op) {
    if (optimizeInputs && requiresResolvedNets(op))
      optimizeInputs = false;
    if (auto net = dyn_cast<semantic::SVNetSymbolOp>(op)) {
      if (!isCompileTimeOnlyInstanceMember(net))
        nets[getHierarchyName(net)] = net;
    }
    if (auto call = dyn_cast<semantic::SVCallExpressionOp>(op))
      hasAnnotatedTimingOrSwitches |= call.getCalleeName() == "$sdf_annotate";
    if (auto primitive = dyn_cast<semantic::SVPrimitiveInstanceSymbolOp>(op))
      if (auto name = primitive->getAttrOfType<StringAttr>("primitive_name"))
        hasAnnotatedTimingOrSwitches |= name.getValue() == "tran" ||
                                        name.getValue() == "rtran" ||
                                        name.getValue().starts_with("tranif") ||
                                        name.getValue().starts_with("rtranif");
    if (isStaticFormal(op)) {
      auto type = op->getAttrOfType<TypeAttr>("semantic_type");
      if (type && isa<semantic::EventType>(type.getValue()))
        result.eventCellPaths.insert(getHierarchyName(op));
      return;
    }
    if (isa<semantic::SVMemberAccessExpressionOp>(op)) {
      auto type = op->getAttrOfType<TypeAttr>("semantic_type");
      auto member = op->getAttrOfType<StringAttr>("member_name");
      SmallVector<Operation *> receiver = getChildren(op);
      auto handle =
          receiver.empty()
              ? TypeAttr{}
              : receiver.front()->getAttrOfType<TypeAttr>("semantic_type");
      if (type && member && handle &&
          isa<semantic::VirtualInterfaceType>(handle.getValue())) {
        virtualMembers.insert(member.getValue());
        if (isa<semantic::EventType>(type.getValue()))
          virtualEventMembers.insert(member.getValue());
      }
      return;
    }
    if (auto variable = dyn_cast<semantic::SVVariableSymbolOp>(op)) {
      auto type = variable->getAttrOfType<TypeAttr>("semantic_type");
      if (type && isa<semantic::EventType>(type.getValue()) &&
          getInterfaceMemberOwner(op))
        interfaceEvents.push_back(op);
      if (type && isa<semantic::EventType>(type.getValue()) &&
          (!getChildren(op).empty() || isStaticReturnVariable(op)))
        result.eventCellPaths.insert(getHierarchyName(op));
      return;
    }
    if (auto property = dyn_cast<semantic::SVClassPropertySymbolOp>(op)) {
      auto type = property->getAttrOfType<TypeAttr>("semantic_type");
      if (type && isa<semantic::EventType>(type.getValue()) &&
          !getChildren(op).empty())
        result.eventCellPaths.insert(getHierarchyName(op));
      return;
    }
    if (auto create = dyn_cast<semantic::SVNewCovergroupExpressionOp>(op)) {
      auto type = create->getAttrOfType<TypeAttr>("semantic_type");
      auto found = type ? covergroupEventRefs.find(type.getValue())
                        : covergroupEventRefs.end();
      if (found != covergroupEventRefs.end()) {
        auto actuals = getChildren(create);
        for (unsigned position : found->second)
          if (position < actuals.size())
            collectEventCellReferences(actuals[position]);
      }
      return;
    }
    if (auto assignment = dyn_cast<semantic::SVAssignmentExpressionOp>(op)) {
      SmallVector<Operation *> children = getChildren(assignment);
      size_t destination = assignment.getHasTimingControl() ? 1 : 0;
      if (destination < children.size())
        collectEventCellReferences(children[destination]);
      return;
    }
    if (auto call = dyn_cast<semantic::SVCallExpressionOp>(op);
        call && call.getHasOutputArguments()) {
      for (Operation *child : getChildren(call))
        collectEventCellReferences(child);
      return;
    }
    if (auto alias = dyn_cast<semantic::SVNetAliasSymbolOp>(op)) {
      recordNetAlias(alias);
      return;
    }
    auto connection = dyn_cast<semantic::SVPortConnectionOp>(op);
    if (!connection)
      return;
    if (isCompileTimeOnlyInstanceMember(connection))
      return;
    result.connections.push_back(connection);
    if (connection.getDirection() == semantic::SVArgumentDirection::In &&
        isa<semantic::EventType>(connection.getFormalType())) {
      StringRef internal = connection.getInternalPath().value_or(StringRef{});
      Operation *actual = getSingleRegionRoot(connection.getActual());
      FailureOr<StaticStorageView> view =
          actual ? getStaticStorageView(actual)
                 : FailureOr<StaticStorageView>(failure());
      if (internal.empty()) {
        emitError(getSemanticLocation(connection))
            << "event input port has no internal event object";
        invalid = true;
      } else {
        eventInputs.push_back(
            {connection, internal.str(),
             succeeded(view) ? std::optional(*view) : std::nullopt});
      }
      return;
    }
    bool aggregateInput =
        connection.getDirection() == semantic::SVArgumentDirection::In;
    if ((aggregateInput ||
         (connection.getDirection() == semantic::SVArgumentDirection::Out &&
          !connection.getIsNet())) &&
        !isa<semantic::EventType>(connection.getFormalType()) &&
        containsEventHandle(connection.getFormalType())) {
      StringRef internal = connection.getInternalPath().value_or(StringRef{});
      if (internal.empty())
        return;
      Operation *actual = aggregateInput
                              ? getSingleRegionRoot(connection.getActual())
                              : getPortActualLValue(connection);
      FailureOr<StaticStorageView> view =
          actual ? getStaticStorageView(actual)
                 : FailureOr<StaticStorageView>(failure());
      if (auto type = actual ? actual->getAttrOfType<TypeAttr>("semantic_type")
                             : TypeAttr{};
          !type || type.getValue() != connection.getFormalType())
        view = failure();
      (aggregateInput ? eventAggregateInputs : eventAggregateOutputs)
          .push_back({connection, internal.str(),
                      succeeded(view) ? std::optional(*view) : std::nullopt});
      return;
    }
    // Only an output port assigns the event it connects to (IEEE 1800-2023
    // 6.5), so the two always name one event, as with a ref port.
    bool eventOutput =
        connection.getDirection() == semantic::SVArgumentDirection::Out &&
        isa<semantic::EventType>(connection.getFormalType()) &&
        !connection.getIsNet();
    if (connection.getDirection() != semantic::SVArgumentDirection::Ref &&
        !eventOutput)
      return;
    StringRef internal = connection.getInternalPath().value_or(StringRef{});
    Operation *actual = eventOutput
                            ? getPortActualLValue(connection)
                            : getSingleRegionRoot(connection.getActual());
    if (eventOutput && !actual)
      return;
    FailureOr<StaticStorageView> view =
        actual ? getStaticStorageView(actual)
               : FailureOr<StaticStorageView>(failure());
    if (internal.empty() || !actual || failed(view)) {
      emitError(getSemanticLocation(connection))
          << "ref port requires a static variable, member, packed selection, "
             "or fixed-array element association";
      invalid = true;
      return;
    }
    // IEEE 1800-2023 6.22.2, 23.3.3.2: the types are equivalent, such as a
    // packed structure and a vector of its width. The port names the bits of
    // the variable as its own type.
    auto viewAsFormal = [&] {
      auto symbol = connection->getAttrOfType<SymbolRefAttr>("internal_symbol");
      Operation *variable =
          symbol ? symbols.lookup(symbol.getLeafReference()) : nullptr;
      FailureOr<Type> formal = variable ? queryNormalizedSemanticType(variable)
                                        : FailureOr<Type>(failure());
      if (failed(formal))
        return false;
      if (*formal == view->viewType)
        return true;
      std::optional<unsigned> width = sim::getPackedWidth(*formal);
      if (!width || width != sim::getPackedWidth(view->viewType) ||
          sim::containsFourStateLeaf(*formal) !=
              sim::containsFourStateLeaf(view->viewType))
        return false;
      view->viewType = *formal;
      return true;
    };
    if (connection.getFormalType() !=
            actual->getAttrOfType<TypeAttr>("semantic_type").getValue() &&
        !viewAsFormal()) {
      emitError(getSemanticLocation(connection))
          << "a ref port of an unpacked type that is equivalent to that of its "
             "variable and not the same, such as an array with other bounds, "
             "is not supported";
      invalid = true;
      return;
    }
    result.aliases[internal] = view->path;
    result.refViews[internal] = *view;
  });
  // Whether a virtual interface may name the port. It selects the port of the
  // instance that it holds, which must then have storage of its own.
  auto isVirtualMember = [&](EventInputCandidate candidate,
                             const llvm::StringSet<> &members) {
    if (!members.contains(
            candidate.connection.getFormalName().value_or(StringRef{})))
      return false;
    auto instance =
        candidate.connection->getParentOfType<semantic::SVInstanceSymbolOp>();
    auto reference =
        instance ? instance->getAttrOfType<SymbolRefAttr>("referenced_symbol")
                 : SymbolRefAttr{};
    auto definition = reference
                          ? dyn_cast_or_null<semantic::SVDefinitionSymbolOp>(
                                symbols.lookup(reference.getLeafReference()))
                          : semantic::SVDefinitionSymbolOp{};
    return !definition || definition.getDefinitionKind() ==
                              semantic::SVDefinitionKind::Interface;
  };
  // Whether the port has an initial value (23.2.2.2), which its own storage
  // holds.
  auto hasInitialValue = [&](EventInputCandidate candidate) {
    auto symbol =
        candidate.connection->getAttrOfType<SymbolRefAttr>("internal_symbol");
    Operation *variable =
        symbol ? symbols.lookup(symbol.getLeafReference()) : nullptr;
    return variable && !getChildren(variable).empty();
  };
  auto isWholeView = [](const StaticStorageView &view) {
    return view.identity && view.offset == 0 && view.packedOffset == 0 &&
           view.indices.empty() && view.rootType == view.viewType;
  };
  // An event is a handle (IEEE 1800-2023 6.17, 15.5), and a process that waits
  // for an event of the port from time zero waits for the one connected to it.
  // The port is therefore the variable it connects to, which only an output
  // port may assign (6.5, 23.3.3). Where a port is connected to another
  // expression, or needs storage of its own, the handles are copied.
  for (SmallVectorImpl<EventInputCandidate> *candidates :
       {&eventAggregateInputs, &eventAggregateOutputs})
    for (EventInputCandidate &candidate : *candidates) {
      bool input = candidate.connection.getDirection() ==
                   semantic::SVArgumentDirection::In;
      if (candidate.actual && !isVirtualMember(candidate, virtualMembers) &&
          (input || !hasInitialValue(candidate))) {
        result.aliases[candidate.internal] = candidate.actual->path;
        result.refViews[candidate.internal] = *candidate.actual;
        llvm::erase(result.connections, candidate.connection);
      } else if (input && nets.contains(candidate.internal)) {
        // A net has no resolution for an event.
        result.valueInputPorts.insert(candidate.internal);
      }
    }
  for (const EventInputCandidate &candidate : eventInputs)
    if (isVirtualMember(candidate, virtualEventMembers)) {
      result.eventCellPaths.insert(candidate.internal);
      result.valueInputPorts.insert(candidate.internal);
    }
  for (Operation *event : interfaceEvents)
    if (virtualEventMembers.contains(getInstanceMemberPath(event)))
      result.eventCellPaths.insert(getHierarchyName(event));
  auto isWholeEventView = [](const StaticStorageView &view) {
    return view.identity && view.offset == 0 && view.packedOffset == 0 &&
           view.indices.empty() && isa<sim::EventType>(view.rootType);
  };
  // Whether `path` is a ref or output port, or one connected to such a port,
  // that names an element or a member rather than an event of its own.
  auto namesPartOfAggregate = [&](StringRef path) {
    for (auto view = result.refViews.find(path); view != result.refViews.end();
         view = result.refViews.find(view->second.path))
      if (!isWholeEventView(view->second))
        return true;
    return false;
  };
  auto isWholeEvent = [&](const EventInputCandidate &candidate) {
    return candidate.actual && isWholeEventView(*candidate.actual) &&
           !namesPartOfAggregate(candidate.actual->path);
  };
  for (const EventInputCandidate &candidate : eventInputs) {
    if (isWholeEvent(candidate))
      continue;
    // A computed actual cannot share one descriptor or cell. Retain a formal
    // cell and executable propagation so handle replacement remains live. An
    // event has no value for a net to resolve, so the formal is a cell also
    // where the port is declared as a net.
    result.eventCellPaths.insert(candidate.internal);
    result.valueInputPorts.insert(candidate.internal);
  }
  using EventDependents = llvm::StringMap<SmallVector<StringRef>>;
  auto addDependents = [](llvm::StringSet<> &paths,
                          const EventDependents &dependents) {
    SmallVector<StringRef> pending;
    for (const auto &path : paths)
      pending.push_back(path.getKey());
    while (!pending.empty()) {
      auto found = dependents.find(pending.pop_back_val());
      if (found == dependents.end())
        continue;
      for (StringRef dependent : found->second) {
        auto [entry, inserted] = paths.insert(dependent);
        if (inserted)
          pending.push_back(entry->getKey());
      }
    }
  };
  // A ref port is the variable it connects to (IEEE 1800-2023 23.3.3.2), so an
  // event that one of them needs in a cell is in that cell for all.
  EventDependents eventDependents;
  for (const auto &[path, view] : result.refViews)
    if (isWholeEventView(view)) {
      eventDependents[path].push_back(view.path);
      eventDependents[view.path].push_back(path);
    }
  addDependents(result.eventCellPaths, eventDependents);
  // Classify the full event-input graph before choosing aliases or executable
  // connections. A live cell may flow through any number of read-only input
  // formals before reaching a child-written formal that needs its own cell.
  // The closure keeps that last edge live instead of freezing a time-zero
  // handle merely because its immediate source formal is itself aliased.
  if (!eventInputs.empty() || !eventAggregateInputs.empty()) {
    llvm::StringSet<> liveEventPaths = result.eventCellPaths;
    // LRM 15.5: aliases share event identity, including future triggers.
    for (const EventInputCandidate &candidate : eventInputs)
      if (isWholeEvent(candidate))
        eventDependents[candidate.actual->path].push_back(candidate.internal);
    addDependents(liveEventPaths, eventDependents);
    std::function<bool(Operation *)> isDependencyFreeEventExpression =
        [&](Operation *expression) {
          if (expression->hasAttr("folded_constant"))
            return true;
          StringRef path;
          if (auto named =
                  dyn_cast<semantic::SVNamedValueExpressionOp>(expression))
            path = named.getReferencedPath();
          else if (auto hierarchical =
                       dyn_cast<semantic::SVHierarchicalValueExpressionOp>(
                           expression))
            path = hierarchical.getReferencedPath();
          if (!path.empty()) {
            FailureOr<Type> type = queryNormalizedSemanticType(expression);
            if (succeeded(type) && isa<sim::EventType>(*type))
              return !liveEventPaths.contains(path) &&
                     !namesPartOfAggregate(path);
            return false;
          }
          if (isa<semantic::SVIntegerLiteralOp,
                  semantic::SVUnbasedUnsizedIntegerLiteralOp>(expression))
            return true;
          if (!isa<semantic::SVConditionalExpressionOp,
                   semantic::SVConversionExpressionOp,
                   semantic::SVSimpleAssignmentPatternExpressionOp>(expression))
            return false;
          SmallVector<Operation *> children = getChildren(expression);
          return !children.empty() &&
                 llvm::all_of(children, isDependencyFreeEventExpression);
        };
    std::function<bool(Operation *)> isPureComputedEventExpression =
        [&](Operation *expression) {
          StringRef name = expression->getName().getStringRef();
          if (!name.starts_with("talos.sv.expression.") ||
              isa<semantic::SVCallExpressionOp,
                  semantic::SVAssignmentExpressionOp>(expression) ||
              name.starts_with("talos.sv.expression.new_"))
            return false;
          if (auto unary =
                  dyn_cast<semantic::SVUnaryExpressionOp>(expression)) {
            using Unary = semantic::SVUnaryOperator;
            Unary kind = unary.getOperatorKind();
            if (kind == Unary::Preincrement || kind == Unary::Predecrement ||
                kind == Unary::Postincrement || kind == Unary::Postdecrement)
              return false;
          }
          SmallVector<Operation *> children = getChildren(expression);
          return llvm::all_of(children, isPureComputedEventExpression);
        };
    for (EventInputCandidate &candidate : eventInputs) {
      if (isWholeEvent(candidate) || candidate.connection.getActualIsConstant())
        continue;
      Operation *actual = getSingleRegionRoot(candidate.connection.getActual());
      bool hasCall = false;
      if (actual)
        actual->walk([&](semantic::SVCallExpressionOp) { hasCall = true; });
      if (hasCall) {
        emitError(getSemanticLocation(candidate.connection))
            << "computed event input startup dependency has unresolved call "
               "effects";
        invalid = true;
      } else if (actual && !isPureComputedEventExpression(actual)) {
        emitError(getSemanticLocation(candidate.connection))
            << "computed event input actual is not a side-effect-free event "
               "expression";
        invalid = true;
      } else if (actual && isDependencyFreeEventExpression(actual))
        candidate.connection->setAttr(
            "actual_is_constant",
            BoolAttr::get(candidate.connection.getContext(), true));
    }
    // The events of a copied aggregate may all be fixed as well.
    for (EventInputCandidate &candidate : eventAggregateInputs)
      if (Operation *actual =
              getSingleRegionRoot(candidate.connection.getActual());
          actual && !candidate.actual &&
          isDependencyFreeEventExpression(actual))
        candidate.connection->setAttr(
            "actual_is_constant",
            BoolAttr::get(candidate.connection.getContext(), true));
    for (EventInputCandidate &candidate : eventInputs) {
      if (!isWholeEvent(candidate))
        continue;
      bool liveActual = liveEventPaths.contains(candidate.actual->path);
      bool writtenFormal = result.eventCellPaths.contains(candidate.internal);
      if (!writtenFormal) {
        // A read-only input may share either a direct scheduler descriptor or
        // an event cell. The latter remains live without an executable
        // process.
        result.aliases[candidate.internal] = candidate.actual->path;
        continue;
      }
      result.eventCellPaths.insert(candidate.internal);
      if (!liveActual)
        candidate.connection->setAttr(
            "actual_is_constant",
            BoolAttr::get(candidate.connection.getContext(), true));
    }
  }
  // An event port that names the event of its actual needs no assignment.
  llvm::erase_if(
      result.connections, [&](semantic::SVPortConnectionOp connection) {
        StringRef internal = connection.getInternalPath().value_or(StringRef{});
        return isa<semantic::EventType>(connection.getFormalType()) &&
               !internal.empty() && result.aliases.count(internal);
      });

  if (shareContainers && !invalid)
    shareContainerPorts(semanticRoot, symbols, result);

  // IEEE 1800-2023 23.3.3.3, 23.3.3.6, 23.3.3.7: whole, identically typed
  // wire/tri/uwire port nets can use one simulated net. Variable ports and
  // conversions retain their continuous assignments under 23.3.3.2.
  // Keep the source port kind and type in semantic IR. A passive wire in a
  // closed value-only design needs just the value of its one continuous
  // assignment (23.3.3). Unconnected ports keep their net descriptors.
  if (optimizeInputs && !hasAnnotatedTimingOrSwitches) {
    for (semantic::SVPortConnectionOp connection : result.connections) {
      if (connection.getDirection() != semantic::SVArgumentDirection::In ||
          !connection->hasAttr("driven_only_by_input_port") ||
          !getPortActualLValue(connection))
        continue;
      StringRef path = connection.getInternalPath().value_or(StringRef{});
      auto net = nets.lookup(path);
      if (!net || !getChildren(net).empty())
        continue;
      auto type = queryNormalizedSemanticType(net);
      if (failed(type) || !supportsInputNetStorage(*type))
        continue;
      if (!net->hasAttr("inferred_input_net")) {
        // A variable actual cannot collapse with the port net (23.3.3.2).
        // In a two-state datapath the wire and its private value storage
        // also have the same initial value.
        auto *actual = getPortActualLValue(connection);
        if (sim::containsFourStateLeaf(*type) ||
            !isa<semantic::SVNamedValueExpressionOp,
                 semantic::SVHierarchicalValueExpressionOp>(actual))
          continue;
        auto ref = actual->getAttrOfType<SymbolRefAttr>("referenced_symbol");
        if (!ref || !isa_and_nonnull<semantic::SVVariableSymbolOp>(
                        symbols.lookup(ref.getLeafReference().getValue())))
          continue;
      }
      result.valueInputPorts.insert(path);
    }
  }
  // IEEE 1801-2018 6.45 and 9.8 (upf.txt:10021-10029,14929-14951):
  // a selected output needs an HDL-side source and a separate parent
  // publication for the isolation cell. Retain the existing directed port
  // assignment instead of unifying the two wire descriptors.
  llvm::StringMap<upf::UPFDomainOp> isolatedInstances;
  if (auto module = semanticRoot->getParentOfType<ModuleOp>())
    for (auto domain : module.getOps<upf::UPFDomainOp>()) {
      if (!domain.getIsolationControl() && !domain.getIsolationStrategiesAttr() &&
          !domain.getRepeaterStrategiesAttr())
        continue;
      auto extent = domain.getExtentAttr();
      auto boundaries = extent ? extent.getIncluded() : domain.getElements();
      for (auto boundary : boundaries.getAsRange<StringAttr>())
        isolatedInstances.try_emplace(boundary.getValue(), domain);
    }
  if (!isolatedInstances.empty())
    for (auto connection : result.connections) {
      if (connection.getDirection() != semantic::SVArgumentDirection::Out)
        continue;
      auto instance = getHierarchyName(connection->getParentOp());
      auto domain = isolatedInstances.lookup(instance);
      if (domain && mayRequireUPFOutputBoundary(domain, instance,
                                                connection.getFormalPath()))
        result.isolationConnections.insert(connection);
    }
  if (!hasAnnotatedTimingOrSwitches)
    for (semantic::SVPortConnectionOp connection : result.connections) {
      if (result.isolationConnections.contains(connection))
        continue;
      if (connection.getDirection() != semantic::SVArgumentDirection::In &&
          connection.getDirection() != semantic::SVArgumentDirection::Out)
        continue;
      StringRef internal = connection.getInternalPath().value_or(StringRef{});
      auto formal = nets.find(internal);
      Operation *actual = getPortActualLValue(connection);
      if (formal == nets.end() || !actual)
        continue;
      FailureOr<StaticStorageView> view = getStaticStorageView(actual);
      if (failed(view) || !isWholeView(*view))
        continue;
      if (result.valueInputPorts.contains(internal) ||
          result.valueInputPorts.contains(view->path))
        continue;
      auto external = nets.find(view->path);
      if (external == nets.end())
        continue;
      // An input port that is the variable it connects to is no net.
      if (result.aliases.contains(internal) ||
          result.aliases.contains(view->path))
        continue;
      auto eligible = [](semantic::SVNetSymbolOp net) {
        auto kind = net.getNetKind();
        return (kind == semantic::SVNetKind::Wire ||
                kind == semantic::SVNetKind::Tri ||
                kind == semantic::SVNetKind::UWire) &&
               !net.getDelayFs() && !net.getUnsupportedDelay() &&
               !getRuntimeNetDelay(net);
      };
      semantic::SVNetSymbolOp lhs = formal->second, rhs = external->second;
      if (!eligible(lhs) || !eligible(rhs) ||
          lhs.getNetKind() != rhs.getNetKind() ||
          lhs->getAttr("semantic_type") != rhs->getAttr("semantic_type") ||
          connection.getFormalType() != view->semanticType)
        continue;
      if (Operation *expression =
              getSingleRegionRoot(connection.getInternal())) {
        FailureOr<StaticStorageView> low = getStaticStorageView(expression);
        if (failed(low) || !isWholeView(*low) || low->path != internal)
          continue;
      }
      uniteNetAliases(view->path, internal);
    }

  // A whole ref port may itself participate in a net-alias class in prepared
  // MLIR.  Pull every transitive whole-view target into that class.  Selected
  // or aggregate ref views remain directional aliases and are not collapsed.
  llvm::StringSet<> flattenedTargets;
  llvm::StringSet<> queuedAliases;
  SmallVector<std::string> aliasWorklist;
  for (const auto &entry : netAliasParents) {
    queuedAliases.insert(entry.getKey());
    aliasWorklist.push_back(entry.getKey().str());
  }
  while (!aliasWorklist.empty()) {
    std::string formal = aliasWorklist.pop_back_val();
    auto view = result.refViews.find(formal);
    if (view == result.refViews.end() || !isWholeView(view->second))
      continue;
    flattenedTargets.insert(view->second.path);
    uniteNetAliases(formal, view->second.path);
    if (queuedAliases.insert(view->second.path).second)
      aliasWorklist.push_back(view->second.path);
  }

  // Prefer a real flattened target over a formal alias as the descriptor
  // owner.  Lexical selection makes two-port and repeated-alias groups stable
  // regardless of StringMap iteration order.  A cyclic port-only graph has no
  // terminal target and is left for the existing cyclic-port diagnostic.
  llvm::StringMap<std::string> externalCanonicalByRoot;
  llvm::StringSet<> rootsWithFlattenedTargets;
  for (StringRef target : flattenedTargets.keys()) {
    std::string root = findNetAlias(target);
    rootsWithFlattenedTargets.insert(root);
    if (result.aliases.count(target))
      continue;
    auto [it, inserted] =
        externalCanonicalByRoot.try_emplace(root, target.str());
    if (!inserted && target < it->second)
      it->second = target.str();
  }
  for (const auto &entry : netAliasParents) {
    StringRef path = entry.getKey();
    std::string root = findNetAlias(path);
    auto external = externalCanonicalByRoot.find(root);
    if (external == externalCanonicalByRoot.end()) {
      if (rootsWithFlattenedTargets.count(root) || result.aliases.count(path))
        continue;
      if (path != root)
        result.aliases[path] = root;
      continue;
    }
    if (auto view = result.refViews.find(path);
        view != result.refViews.end() && !isWholeView(view->second))
      continue;
    StringRef canonical = external->second;
    if (path != canonical)
      result.aliases[path] = canonical.str();
  }
  semanticRoot->walk([&](semantic::SVModportPortSymbolOp port) {
    if (isCompileTimeOnlyInstanceMember(port))
      return;
    Operation *modport = port->getParentOp();
    Operation *interfaceBody = modport ? modport->getParentOp() : nullptr;
    StringRef path = getHierarchyName(port);
    StringRef base = getHierarchyName(interfaceBody);
    StringRef name = getDebugName(port);
    if (path.empty())
      return;
    if (Operation *expression = getSingleRegionRoot(port.getBody())) {
      if (FailureOr<StaticStorageView> view = getStaticStorageView(expression);
          succeeded(view) && !readsParameter(expression, [&](StringAttr name) {
            return symbols.lookup(name);
          })) {
        result.interfaceAliases[path] = view->path;
        if (!view->identity || view->offset != 0 || view->packedOffset != 0 ||
            !view->indices.empty() || view->rootType != view->viewType)
          result.interfaceViews[path] = *view;
        return;
      }
      // expandModportExpressions replaced each use of this expression.
      return;
    }
    // Older serialized semantic IR did not carry the resolved connection.
    // Its implicit-port spelling aliases the identically named interface item.
    if (port->hasAttr("modport_explicit_connection")) {
      emitError(getSemanticLocation(port))
          << "empty interface modport expression is not executable: " << path;
      invalid = true;
      return;
    }
    if (!base.empty() && !name.empty())
      result.interfaceAliases[path] = (base + Twine(".") + name).str();
  });
  if (invalid)
    return failure();
  return result;
}

bool isAutomaticLocalSymbol(Operation *op) {
  if (isa<semantic::SVPatternVarSymbolOp>(op))
    return true;
  auto statementBlock =
      op->getParentOfType<semantic::SVStatementBlockSymbolOp>();
  auto variable = dyn_cast<semantic::SVVariableSymbolOp>(op);
  if (!variable)
    return statementBlock != nullptr;
  if (variable.getLifetime() == semantic::SVVariableLifetime::Static)
    return false;
  // Zero-time function locals retain their established SSA treatment. Direct
  // task locals need activation-owned storage because the task may suspend.
  if (auto subroutine = op->getParentOfType<semantic::SVSubroutineSymbolOp>();
      subroutine &&
      subroutine.getSubroutineKind() == semantic::SVSubroutineKind::Function)
    return statementBlock != nullptr;
  return variable.getLifetime() == semantic::SVVariableLifetime::Automatic ||
         statementBlock != nullptr;
}

bool isStaticReturnVariable(Operation *op) {
  auto variable = dyn_cast<semantic::SVVariableSymbolOp>(op);
  if (!variable || !variable.getIsCompilerGenerated())
    return false;
  // IEEE 1800-2017 13.4.2 makes every declaration of a static subroutine
  // static, and 13.4.1 gives the return value a variable of its own. Slang
  // always models that compiler-generated variable as automatic, so the
  // subroutine's own lifetime decides here.
  auto subroutine = op->getParentOfType<semantic::SVSubroutineSymbolOp>();
  if (!subroutine ||
      subroutine.getDefaultLifetime() != semantic::SVVariableLifetime::Static)
    return false;
  std::optional<StringRef> returnPath = subroutine.getReturnVariablePath();
  return returnPath && *returnPath == getHierarchyName(op);
}

bool isStaticFormal(Operation *op) {
  auto formal = dyn_cast<semantic::SVFormalArgumentSymbolOp>(op);
  if (!formal || formal.getDirection() == semantic::SVArgumentDirection::Ref)
    return false;
  // A randsequence creates an automatic scope irrespective of the lifetime
  // of the function or task that contains it (IEEE 1800-2017 18.17). Its
  // production formals are activation-owned locals, never static subroutine
  // formals.
  if (op->getParentOfType<semantic::SVRandSeqProductionSymbolOp>())
    return false;
  auto subroutine = op->getParentOfType<semantic::SVSubroutineSymbolOp>();
  return subroutine && subroutine.getDefaultLifetime() ==
                           semantic::SVVariableLifetime::Static;
}

bool isNestedInCodeUnit(Operation *op) {
  for (Operation *parent = op->getParentOp(); parent;
       parent = parent->getParentOp())
    if (isCodeUnit(parent))
      return true;
  return false;
}

uint32_t DesignDescriptorMaterializer::primitiveTerminalDirection(
    semantic::SVPrimitiveInstanceSymbolOp primitive, size_t index,
    Operation *terminal) {
  auto name = primitive->getAttrOfType<StringAttr>("primitive_name");
  StringRef spelling = name ? name.getValue() : StringRef{};
  bool bidirectional = spelling == "tran" || spelling == "rtran" ||
                       spelling == "tranif0" || spelling == "tranif1" ||
                       spelling == "rtranif0" || spelling == "rtranif1";
  if (bidirectional && index < 2)
    return uint32_t{3}; // vpiInout
  return isa<semantic::SVAssignmentExpressionOp>(terminal)
             ? uint32_t{2}
             : uint32_t{1}; // vpiOutput / vpiInput
}

void DesignDescriptorMaterializer::addParameterView(
    Operation *source, sim::SimVPIObjectAnchorOp view) {
  auto [entry, inserted] = parameterViews.try_emplace(source);
  if (inserted)
    parameterViewSources.push_back(source);
  entry->second.push_back(view);
  for (Operation *child : getChildren(source))
    if (auto unavailable =
            dyn_cast<semantic::SVSourceUnsupportedDefaultOp>(child))
      view.setUnavailableDefaultAttr(unavailable.getSyntaxAttr());
}

bool DesignDescriptorMaterializer::hasSeparateLexicalClass(
    semantic::SVClassTypeOp classType) {
  return classType.getLexicalDefinitionAttr() ||
         isa<semantic::SVGenericClassDefSymbolOp>(classType->getParentOp());
}

sim::VPIPropertySetAttr
DesignDescriptorMaterializer::driverProperties(Operation *source) {
  int32_t defaultStrength = 0;
  std::optional<semantic::SVDriveStrength> strength0, strength1;
  bool ignore0 = false, ignore1 = false;
  if (auto assignment =
          dyn_cast<semantic::SVContinuousAssignSymbolOp>(source)) {
    defaultStrength = 64; // IEEE 10.3: strong0 and strong1.
    strength0 = assignment.getDriveStrength0();
    strength1 = assignment.getDriveStrength1();
  } else if (auto net = dyn_cast<semantic::SVNetSymbolOp>(source)) {
    defaultStrength = 64; // A net declaration assignment is continuous.
    strength0 = net.getDriveStrength0();
    strength1 = net.getDriveStrength1();
  } else if (auto primitive =
                 dyn_cast<semantic::SVPrimitiveInstanceSymbolOp>(source)) {
    if (primitive->hasAttr("udp_metadata"))
      return {};
    auto name = primitive->getAttrOfType<StringAttr>("primitive_name");
    const auto *subtype = name ? reflection::findVPIBuiltinPrimitive(
                                     std::string_view(name.getValue()))
                               : nullptr;
    if (!subtype || !subtype->defaultDriveStrength)
      return {};
    defaultStrength = subtype->defaultDriveStrength;
    strength0 = primitive.getDriveStrength0();
    strength1 = primitive.getDriveStrength1();
    // IEEE 28.10 ignores the unused pull-source polarity. Keep the same
    // canonical pull value as executable driver lowering for that polarity.
    ignore0 = subtype->value == 25;
    ignore1 = subtype->value == 26;
  } else {
    return {};
  }
  SmallVector<Attribute> properties;
  auto add = [&](uint32_t selector,
                 std::optional<semantic::SVDriveStrength> strength,
                 bool ignored) {
    if (ignored || !strength || vpiDriveStrength(*strength) == defaultStrength)
      return;
    properties.push_back(sim::VPIPropertyAttr::get(
        builder.getContext(), builder.getI32IntegerAttr(selector),
        builder.getI32IntegerAttr(vpiDriveStrength(*strength))));
  };
  add(31, strength0, ignore0);
  add(32, strength1, ignore1);
  if (properties.empty())
    return {};
  return sim::VPIPropertySetAttr::get(builder.getContext(),
                                      builder.getArrayAttr(properties));
}

sim::VPIPropertySetAttr DesignDescriptorMaterializer::identityProperties(
    Operation *source, VPIKind sourceKind,
    semantic::SVConcurrentAssertionStatementOp assertion) {
  SmallVector<Attribute> properties;
  if (auto strengths = driverProperties(source))
    llvm::append_range(properties, strengths.getProperties());
  auto addBoolean = [&](uint32_t selector, bool value) {
    if (!value)
      return;
    properties.push_back(sim::VPIPropertyAttr::get(
        builder.getContext(), builder.getI32IntegerAttr(selector),
        builder.getBoolAttr(true)));
  };
  auto addString = [&](uint32_t selector, StringAttr value) {
    if (!value)
      return;
    properties.push_back(sim::VPIPropertyAttr::get(
        builder.getContext(), builder.getI32IntegerAttr(selector), value));
  };

  bool top = false;
  if (BoolAttr frozen = sim::get<sim::metadata::VpiTop>(source)) {
    top = frozen.getValue();
  } else if (auto body = dyn_cast<semantic::SVInstanceBodySymbolOp>(source)) {
    Operation *instance = body->getParentOp();
    top = isa_and_nonnull<semantic::SVInstanceSymbolOp>(instance) &&
          isa_and_nonnull<semantic::SVRootSymbolOp>(instance->getParentOp());
  }
  if (sourceKind == VPIKind::Package) {
    top = true;
    // The VPI image owns its package and compilation-unit declarations
    // independently of DPI and of their shared physical root storage.
    for (Operation *scope = source; scope; scope = scope->getParentOp()) {
      auto unit = scope->getAttrOfType<IntegerAttr>("time_unit_fs");
      auto precision = scope->getAttrOfType<IntegerAttr>("time_precision_fs");
      if (!unit && !precision)
        continue;
      auto exponent = [](IntegerAttr value) {
        return value ? dpi::getTimeExponent(value.getValue().getLimitedValue())
                     : std::nullopt;
      };
      auto u = exponent(unit), p = exponent(precision);
      if (!u || !p || *u < *p) {
        emitError(getSemanticLocation(source)) << "invalid package time scale";
        invalid = true;
        break;
      }
      properties.push_back(sim::VPIPropertyAttr::get(
          builder.getContext(), builder.getI32IntegerAttr(11),
          builder.getI32IntegerAttr(*u)));
      properties.push_back(sim::VPIPropertyAttr::get(
          builder.getContext(), builder.getI32IntegerAttr(12),
          builder.getI32IntegerAttr(*p)));
      break;
    }
  }
  BoolAttr cell = sim::get<sim::metadata::VpiCellInstance>(source);
  BoolAttr automatic = sim::get<sim::metadata::VpiAutomatic>(source);
  bool isAutomatic = automatic && automatic.getValue();
  if (auto subroutine = dyn_cast<semantic::SVSubroutineSymbolOp>(source))
    isAutomatic = subroutine.getDefaultLifetime() ==
                  semantic::SVVariableLifetime::Automatic;
  if (auto method = dyn_cast<semantic::SVSourceClassMethodSymbolOp>(source))
    isAutomatic =
        method.getDefaultLifetime() == semantic::SVVariableLifetime::Automatic;
  // A named event anchor takes the lifetime of its own declaration, such as a
  // static event in an automatic task. Automatic events are frame locals.
  if (auto variable = dyn_cast<semantic::SVVariableSymbolOp>(source))
    isAutomatic =
        variable.getLifetime() == semantic::SVVariableLifetime::Automatic;
  auto addMethodProperties = [&](semantic::SVVisibility visibility,
                                 bool isMethod) {
    int32_t value = 1; // vpiPublicVis
    switch (visibility) {
    case semantic::SVVisibility::Public:
      break;
    case semantic::SVVisibility::Protected:
      value = 2;
      break;
    case semantic::SVVisibility::Local:
      value = 3;
      break;
    }
    properties.push_back(sim::VPIPropertyAttr::get(
        builder.getContext(), builder.getI32IntegerAttr(620),
        builder.getI32IntegerAttr(value)));
    addBoolean(645, isMethod);
  };
  // IEEE 1800-2023 37.31 (LRM lines 68468–68478): vpiVirtual belongs to
  // the lexical definition, including an unspecialized generic class.
  if (sourceKind == VPIKind::ClassDefn) {
    BoolAttr virtuality;
    if (auto definition = dyn_cast<semantic::SVClassTypeOp>(source))
      virtuality = definition.getIsAbstractAttr();
    else if (auto definition =
                 dyn_cast<semantic::SVGenericClassDefSymbolOp>(source))
      virtuality = definition.getIsAbstractAttr();
    else
      virtuality = cast<semantic::SVSourceClassDefinitionSymbolOp>(source)
                       .getIsAbstractAttr();
    if (virtuality) {
      constexpr uint32_t virtualProperty = 635;
      properties.push_back(sim::VPIPropertyAttr::get(
          builder.getContext(), builder.getI32IntegerAttr(virtualProperty),
          virtuality));
    }
  }
  if (auto method = dyn_cast<semantic::SVSourceClassMethodSymbolOp>(source)) {
    addMethodProperties(method.getMemberVisibility(), true);
    BoolAttr virtuality = method.getSourceVirtualityAttr();
    if (!virtuality &&
        (method.getIsDeclaredVirtualAttr() || method.getIsPureAttr()))
      virtuality = builder.getBoolAttr(true);
    if (!virtuality &&
        (method.getIsStaticAttr() || method.getIsConstructorAttr()))
      virtuality = builder.getBoolAttr(false);
    if (virtuality)
      properties.push_back(sim::VPIPropertyAttr::get(
          builder.getContext(), builder.getI32IntegerAttr(635), virtuality));
  }
  if (auto subroutine = dyn_cast<semantic::SVSubroutineSymbolOp>(source)) {
    addMethodProperties(subroutine.getMemberVisibility(),
                        isa<semantic::SVClassTypeOp>(source->getParentOp()));
    properties.push_back(sim::VPIPropertyAttr::get(
        builder.getContext(), builder.getI32IntegerAttr(635),
        builder.getBoolAttr(static_cast<bool>(subroutine.getIsVirtualAttr()))));
    // IEEE 37.41 detail 6 defines these exact DPI access modes. Ordinary
    // extern class prototypes are not interface tf declarations.
    int32_t access = subroutine.getDpiExportCIdentifierAttr() ? 3
                     : subroutine.getIsDpiImportAttr()        ? 4
                                                              : 0;
    if (access) {
      properties.push_back(sim::VPIPropertyAttr::get(
          builder.getContext(), builder.getI32IntegerAttr(604),
          builder.getI32IntegerAttr(access)));
      addBoolean(665,
                 subroutine.getIsDpiImportAttr() && subroutine.getIsPureAttr());
      addBoolean(666, subroutine.getIsDpiContext().value_or(false));
      properties.push_back(sim::VPIPropertyAttr::get(
          builder.getContext(), builder.getI32IntegerAttr(667),
          builder.getI32IntegerAttr(
              subroutine.getDpiLegacy().value_or(false) ? 1 : 2)));
      addString(668, subroutine.getIsDpiImportAttr()
                         ? subroutine.getDpiCIdentifierAttr()
                         : subroutine.getDpiExportCIdentifierAttr());
    }
  }
  if (auto parameter =
          dyn_cast<semantic::SVSourceValueParameterSymbolOp>(source))
    addBoolean(70, static_cast<bool>(parameter.getIsLocalParamAttr()));
  if (auto constraint = dyn_cast<semantic::SVConstraintBlockSymbolOp>(source))
    isAutomatic = !constraint.getIsStatic().value_or(false);
  if (auto constraint =
          dyn_cast<semantic::SVSourceClassConstraintSymbolOp>(source))
    isAutomatic = !constraint.getIsStaticAttr();
  if (sourceKind == VPIKind::Module) {
    addBoolean(7, top);                     // vpiTopModule
    addBoolean(8, cell && cell.getValue()); // vpiCellInstance
    // vpiDefDecayTime is an int; `infinite has no integer value, so it and
    // an absent directive leave the property unavailable.
    if (auto decay = sim::get<sim::metadata::DefaultDecayTime>(source))
      if (std::isfinite(decay.getValueAsDouble()))
        properties.push_back(sim::VPIPropertyAttr::get(
            builder.getContext(), builder.getI32IntegerAttr(48),
            builder.getI32IntegerAttr(
                static_cast<int32_t>(std::llround(decay.getValueAsDouble())))));
  }
  // IEEE 1800-2023 E.4 to E.7: the delay mode in force at the instance.
  if (sourceKind == VPIKind::Module || sourceKind == VPIKind::Interface ||
      sourceKind == VPIKind::Program)
    if (auto mode = sim::get<sim::metadata::VpiDefDelayMode>(source))
      properties.push_back(sim::VPIPropertyAttr::get(
          builder.getContext(), builder.getI32IntegerAttr(47), mode));
  // Packages are their own declaration instances and have no shared
  // definition.
  if (sourceKind == VPIKind::Package)
    if (auto netType = sim::get<sim::metadata::VpiDefNetType>(source))
      properties.push_back(sim::VPIPropertyAttr::get(
          builder.getContext(), builder.getI32IntegerAttr(13), netType));
  StringAttr definitionName =
      sim::get<sim::metadata::VpiDefinitionName>(source);
  if (!definitionName)
    if (auto body = dyn_cast<semantic::SVInstanceBodySymbolOp>(source))
      if (auto instance = dyn_cast_or_null<semantic::SVInstanceSymbolOp>(
              body->getParentOp()))
        if (auto reference = instance.getReferencedSymbolAttr()) {
          auto found = definitionNames.find(reference.getLeafReference());
          if (found != definitionNames.end())
            definitionName = found->second;
        }
  if (!definitionName && isa<semantic::SVPackageSymbolOp>(source))
    definitionName = builder.getStringAttr(getDebugName(source));
  // Compilation units have no declared definition name. Use the same
  // implementation-defined `$unit` spelling as their special-access name.
  if (!definitionName && isa<semantic::SVCompilationUnitSymbolOp>(source))
    definitionName = builder.getStringAttr("$unit");
  // Production frontend IR freezes the definition identity on every
  // instance. Keep hand-authored and partially lowered MLIR valid when that
  // optional provenance is absent: sparse fixed properties represent the
  // lack of a value by omitting the record, and the runtime reports the
  // property as unavailable instead of inventing a definition name.
  addString(9, definitionName); // vpiDefName
  addBoolean(50, isAutomatic);  // vpiAutomatic
  if (auto parameter = dyn_cast<semantic::SVParameterSymbolOp>(source))
    addBoolean(70, static_cast<bool>(parameter.getIsLocalParamAttr()));
  if (auto parameter = dyn_cast<semantic::SVTypeParameterSymbolOp>(source))
    addBoolean(70, static_cast<bool>(parameter.getIsLocalParamAttr()));
  if (auto parameter =
          dyn_cast<semantic::SVSourceTypeParameterSymbolOp>(source))
    addBoolean(70, static_cast<bool>(parameter.getIsLocalParamAttr()));
  if (sourceKind == VPIKind::InterfaceTfDecl) {
    auto prototype = cast<semantic::SVMethodPrototypeSymbolOp>(source);
    constexpr uint32_t accessTypeProperty = 604;
    constexpr uint32_t forkJoinAccess = 1;
    constexpr uint32_t externAccess = 2;
    uint32_t access = prototype.getIsForkJoin().value_or(false) ? forkJoinAccess
                                                                : externAccess;
    properties.push_back(sim::VPIPropertyAttr::get(
        builder.getContext(), builder.getI32IntegerAttr(accessTypeProperty),
        builder.getI32IntegerAttr(access)));
  }
  if (auto constraint = dyn_cast<semantic::SVConstraintBlockSymbolOp>(source))
    properties.push_back(sim::VPIPropertyAttr::get(
        builder.getContext(), builder.getI32IntegerAttr(604), // vpiAccessType
        builder.getI32IntegerAttr(constraint.getOutOfBlockIndex() != 0
                                      ? 2 // vpiExternAcc
                                      : 0)));
  if (auto constraint =
          dyn_cast<semantic::SVSourceClassConstraintSymbolOp>(source))
    properties.push_back(sim::VPIPropertyAttr::get(
        builder.getContext(), builder.getI32IntegerAttr(604),
        builder.getI32IntegerAttr(constraint.getHasExternalDefinition() ? 2
                                                                        : 0)));
  if (sourceKind == VPIKind::Constraint)
    addString(2, builder.getStringAttr(getDebugName(source)));
  // IEEE 1800-2023 14.3 and 37.48. A written delay or edge replaces
  // the whole default skew for that direction.
  auto defaultEdge = [](Operation *block, bool input) -> uint16_t {
    auto edge = block->getAttrOfType<semantic::EdgeKindAttr>(
        input ? "clocking_default_input_edge" : "clocking_default_output_edge");
    return edge ? uint16_t(edge.getValue()) : 0;
  };
  auto addClockingEdge = [&](uint32_t selector, uint16_t edge) {
    properties.push_back(sim::VPIPropertyAttr::get(
        builder.getContext(), builder.getI32IntegerAttr(selector),
        builder.getI32IntegerAttr(reflection::vpiClockingEdgeValue(edge))));
  };
  if (sourceKind == VPIKind::ClockingBlock) {
    addClockingEdge(651, defaultEdge(source, true));
    addClockingEdge(652, defaultEdge(source, false));
  }
  if (auto io = dyn_cast<semantic::SVClockVarSymbolOp>(source)) {
    uint32_t direction = 0;
    switch (io.getDirection()) {
    case semantic::SVArgumentDirection::In:
      direction = 1;
      break;
    case semantic::SVArgumentDirection::Out:
      direction = 2;
      break;
    case semantic::SVArgumentDirection::InOut:
      direction = 3;
      break;
    default:
      break;
    }
    properties.push_back(sim::VPIPropertyAttr::get(
        builder.getContext(), builder.getI32IntegerAttr(20),
        builder.getI32IntegerAttr(direction)));
    uint16_t input = uint16_t(io.getInputEdge());
    uint16_t output = uint16_t(io.getOutputEdge());
    if (!input && !io.getHasInputDelay())
      input = defaultEdge(source->getParentOp(), true);
    if (!output && !io.getHasOutputDelay())
      output = defaultEdge(source->getParentOp(), false);
    addClockingEdge(651, (direction & 1) ? input : 0);
    addClockingEdge(652, (direction & 2) ? output : 0);
  }
  if (sourceKind == VPIKind::GenScope) {
    // IEEE 1800-2023 37.85 detail 2. Loop entries share the source name
    // of their parent generate array, even though each entry is nameless.
    Operation *namingSource = source;
    if (isa<semantic::SVGenerateBlockArraySymbolOp>(source->getParentOp()))
      namingSource = source->getParentOp();
    addBoolean(26, sim::has<sim::metadata::VpiImplicitGenerate>(namingSource));
  }
  if (reflection::vpiObjectSetContains(
          reflection::VPIObjectSetID::ConcurrentAssertionObjects,
          uint32_t(sourceKind)))
    appendAssertionEndLocation(source, properties);
  if (assertion) {
    auto addAssertionProperty = [&](uint32_t selector, BoolAttr value) {
      if (value)
        properties.push_back(sim::VPIPropertyAttr::get(
            builder.getContext(), builder.getI32IntegerAttr(selector), value));
    };
    addAssertionProperty(
        649, sim::get<sim::metadata::VpiAssertionClockOrigin>(assertion));
    if (sourceKind == VPIKind::Cover)
      addAssertionProperty(
          659, builder.getBoolAttr(assertion.getAssertionKind() ==
                                   semantic::SVAssertionKind::CoverSequence));
  }
  addBoolean(600, top); // vpiTop
  addBoolean(602, isa<semantic::SVCompilationUnitSymbolOp>(source));

  if (properties.empty())
    return sim::VPIPropertySetAttr{};
  llvm::sort(properties, [](Attribute lhs, Attribute rhs) {
    return cast<sim::VPIPropertyAttr>(lhs).getSelector().getInt() <
           cast<sim::VPIPropertyAttr>(rhs).getSelector().getInt();
  });
  return sim::VPIPropertySetAttr::get(builder.getContext(),
                                      builder.getArrayAttr(properties));
}

FlatSymbolRefAttr
DesignDescriptorMaterializer::ownerAnchorFor(Operation *member) {
  for (Operation *cursor = member; cursor; cursor = cursor->getParentOp()) {
    if (FlatSymbolRefAttr anchor = anchorSymbols.lookup(cursor))
      return anchor;
    if (FlatSymbolRefAttr typespec = classTypespecSymbols.lookup(cursor))
      return typespec;
    if (isa<semantic::SVStatementBlockSymbolOp, semantic::SVCovergroupTypeOp>(
            cursor))
      return {};
  }
  return {};
}

Operation *DesignDescriptorMaterializer::proceduralOwnerFor(Operation *member) {
  if (ownerAnchorFor(member))
    return nullptr;
  for (Operation *cursor = member; cursor; cursor = cursor->getParentOp())
    if (isa<semantic::SVStatementBlockSymbolOp>(cursor))
      return cursor;
  return nullptr;
}

SymbolRefAttr DesignDescriptorMaterializer::getSemanticSymbolReference(
    Operation *symbol, bool collapseTransparentWrappers) {
  SmallVector<Operation *> path;
  for (Operation *current = symbol; current; current = current->getParentOp())
    if (isa<SymbolOpInterface>(current))
      path.push_back(current);
  std::reverse(path.begin(), path.end());
  SmallVector<StringAttr> names;
  for (auto [index, current] : llvm::enumerate(path)) {
    // Frontend semantic references omit wrappers around elaborated instance
    // bodies, generic-class specializations and out-of-block method bodies
    // (whose semantic parent is the class, 8.24). Preserve the target symbol
    // itself and every component that participates in frontend identity.
    if (collapseTransparentWrappers && current != symbol &&
        index + 1 < path.size() && path[index + 1]->getParentOp() == current &&
        ((isa<semantic::SVInstanceSymbolOp>(current) &&
          isa<semantic::SVInstanceBodySymbolOp>(path[index + 1])) ||
         (isa<semantic::SVCheckerInstanceSymbolOp>(current) &&
          isa<semantic::SVCheckerInstanceBodySymbolOp>(path[index + 1])) ||
         (isa<semantic::SVGenericClassDefSymbolOp>(current) &&
          isa<semantic::SVClassTypeOp>(path[index + 1])) ||
         (isa<semantic::SVMethodPrototypeSymbolOp>(current) &&
          isa<semantic::SVSubroutineSymbolOp>(path[index + 1]))))
      continue;
    names.push_back(SymbolTable::getSymbolName(current));
  }
  SmallVector<FlatSymbolRefAttr> nested;
  for (StringAttr name : ArrayRef(names).drop_front())
    nested.push_back(FlatSymbolRefAttr::get(name));
  return SymbolRefAttr::get(names.front(), nested);
}

static std::pair<Attribute, Attribute>
getInterfaceTypedefKey(semantic::SVTypeAliasTypeOp alias) {
  auto body = alias->getParentOfType<semantic::SVInstanceBodySymbolOp>();
  Attribute identity =
      body ? body->getAttr("virtual_interface_identity") : Attribute{};
  return {identity,
          StringAttr::get(alias->getContext(), getInstanceMemberPath(alias))};
}

void DesignDescriptorMaterializer::indexInterfaceTypedefs() {
  for (semantic::SVTypeAliasTypeOp alias : typeAliases)
    if (auto key = getInterfaceTypedefKey(alias); key.first)
      interfaceTypedefs.try_emplace(key, alias);
}

Operation *DesignDescriptorMaterializer::typedefInInstanceFor(
    semantic::SVTypeAliasTypeOp alias) {
  if (!isCompileTimeOnlyInstanceMember(alias))
    return nullptr;
  auto key = getInterfaceTypedefKey(alias);
  return key.first ? interfaceTypedefs.lookup(key) : nullptr;
}

bool DesignDescriptorMaterializer::hasNoTypespec(
    semantic::SVTypeAliasTypeOp alias) {
  // IEEE 1800-2023 19.6.1.3: a cross's CrossValType and CrossQueueType have no
  // VPI object (ownerAnchorFor stops at the covergroup), so a local of those
  // types records no typespec. A covergroup has no typespec either (37.25).
  auto type =
      alias ? alias->getAttrOfType<TypeAttr>("semantic_type") : TypeAttr{};
  if (type && isa<semantic::CovergroupHandleType>(type.getValue()))
    return true;
  return alias && (alias->getParentOfType<semantic::SVCovergroupTypeOp>() ||
                   (isCompileTimeOnlyInstanceMember(alias) &&
                    !aliasSymbols.contains(alias)));
}

semantic::SVNetTypeOp
DesignDescriptorMaterializer::resolveSourceNettype(SymbolRefAttr reference) {
  auto found = nettypesByReference.find(reference);
  return found == nettypesByReference.end() ? semantic::SVNetTypeOp{}
                                            : found->second;
}

semantic::SVTypeAliasTypeOp
DesignDescriptorMaterializer::resolveAlias(Operation *,
                                           SymbolRefAttr reference) {
  auto found = aliasesBySymbolReference.find(reference);
  return found == aliasesBySymbolReference.end() ? semantic::SVTypeAliasTypeOp{}
                                                 : found->second;
}

FailureOr<ArrayAttr>
DesignDescriptorMaterializer::remapTypedefLayers(Operation *owner,
                                                 ArrayAttr layers) {
  if (!layers)
    return ArrayAttr{};
  SmallVector<Attribute> remappedLayers;
  remappedLayers.reserve(layers.size());
  for (Attribute rawLayer : layers) {
    auto layer = dyn_cast<DictionaryAttr>(rawLayer);
    auto path =
        layer ? layer.getAs<DenseI64ArrayAttr>("path") : DenseI64ArrayAttr{};
    auto sourceAliases =
        layer ? layer.getAs<ArrayAttr>("aliases") : ArrayAttr{};
    if (!path || !sourceAliases) {
      emitError(getSemanticLocation(owner))
          << "malformed VPI typedef-layer inventory";
      return failure();
    }
    SmallVector<Attribute> remappedAliases;
    remappedAliases.reserve(sourceAliases.size());
    for (Attribute rawAlias : sourceAliases) {
      auto sourceReference = dyn_cast<SymbolRefAttr>(rawAlias);
      auto sourceAlias = sourceReference ? resolveAlias(owner, sourceReference)
                                         : semantic::SVTypeAliasTypeOp{};
      if (hasNoTypespec(sourceAlias))
        continue;
      auto mapped =
          sourceAlias ? aliasSymbols.find(sourceAlias) : aliasSymbols.end();
      if (mapped == aliasSymbols.end()) {
        emitError(getSemanticLocation(owner))
            << "VPI typedef layer cannot resolve its simulation alias";
        return failure();
      }
      remappedAliases.push_back(mapped->second);
    }
    if (remappedAliases.empty())
      continue;
    remappedLayers.push_back(builder.getDictionaryAttr(
        {builder.getNamedAttr("path", path),
         builder.getNamedAttr("aliases",
                              builder.getArrayAttr(remappedAliases))}));
  }
  return builder.getArrayAttr(remappedLayers);
}

ArrayAttr DesignDescriptorMaterializer::typedefLayersFor(Operation *owner) {
  FailureOr<ArrayAttr> layers = remapTypedefLayers(
      owner, owner->getAttrOfType<ArrayAttr>(vpiTypedefLayersAttrName));
  if (failed(layers)) {
    invalid = true;
    return {};
  }
  return *layers;
}

Attribute
DesignDescriptorMaterializer::getEnumIdentity(Operation *operation,
                                              sim::VPITypeSemanticsAttr type) {
  if (auto identity =
          operation->getAttrOfType<IntegerAttr>(vpiSourceTypeIdentityAttrName))
    return builder.getArrayAttr(
        {builder.getStringAttr("source-type"), identity});
  Attribute owner = ownerAnchorFor(operation);
  if (!owner)
    if (Operation *block = proceduralOwnerFor(operation))
      owner = getSemanticSymbolReference(block, true);
  if (!owner)
    owner = builder.getUnitAttr();
  return builder.getArrayAttr(
      {builder.getStringAttr("lexical-owner"), owner,
       type.getName() ? type.getName() : builder.getStringAttr("")});
}

sim::VPIPropertySetAttr
DesignDescriptorMaterializer::classPropertyFacts(Operation *source,
                                                 uint32_t kind) {
  SmallVector<Attribute> properties;
  auto add = [&](uint32_t selector, Attribute value) {
    if (reflection::findVPIProperty(kind, selector))
      properties.push_back(sim::VPIPropertyAttr::get(
          builder.getContext(), builder.getI32IntegerAttr(selector), value));
  };
  auto lifetime =
      source->getAttrOfType<semantic::SVVariableLifetimeAttr>("lifetime");
  auto visibility =
      source->getAttrOfType<semantic::SVVisibilityAttr>("member_visibility");
  auto random = source->getAttrOfType<semantic::SVRandModeAttr>("rand_mode");
  add(2, builder.getStringAttr(getDebugName(source)));
  if (lifetime)
    add(50, builder.getBoolAttr(lifetime.getValue() ==
                                semantic::SVVariableLifetime::Automatic));
  if (random) {
    int32_t value = 1;
    switch (random.getValue()) {
    case semantic::SVRandMode::None:
      break;
    case semantic::SVRandMode::Rand:
      value = 2;
      break;
    case semantic::SVRandMode::RandC:
      value = 3;
      break;
    }
    add(610, builder.getI32IntegerAttr(value));
  }
  auto constant = source->getAttr("is_const");
  add(612, builder.getBoolAttr(isa_and_nonnull<UnitAttr>(constant) ||
                               (isa_and_nonnull<BoolAttr>(constant) &&
                                cast<BoolAttr>(constant).getValue())));
  if (visibility) {
    int32_t value = 1;
    switch (visibility.getValue()) {
    case semantic::SVVisibility::Public:
      break;
    case semantic::SVVisibility::Protected:
      value = 2;
      break;
    case semantic::SVVisibility::Local:
      value = 3;
      break;
    }
    add(620, builder.getI32IntegerAttr(value));
  }
  return sim::VPIPropertySetAttr::get(builder.getContext(),
                                      builder.getArrayAttr(properties));
}

bool DesignDescriptorMaterializer::isBuiltinVPIClass(sim::VPITypeKind kind) {
  return kind == sim::VPITypeKind::Process ||
         kind == sim::VPITypeKind::Semaphore ||
         kind == sim::VPITypeKind::Mailbox;
}

void DesignDescriptorMaterializer::retainClassLocalName(
    Operation *source, sim::SimVPITypespecDeclOp declaration) {
  if (auto name = source->getAttrOfType<StringAttr>(classVPILocalNameAttr)) {
    auto property = sim::VPIPropertyAttr::get(
        builder.getContext(), builder.getI32IntegerAttr(2), name);
    declaration->setAttr(
        "vpi_properties",
        sim::VPIPropertySetAttr::get(builder.getContext(),
                                     builder.getArrayAttr({property})));
  }
}

FlatSymbolRefAttr DesignDescriptorMaterializer::internBuiltinTypespec(
    sim::VPITypeSemanticsAttr semantic, Operation *use, bool requireSource) {
  auto canonical = sim::stripVPITypedefAliases(semantic);
  if (auto found = builtinClassTypespecs.find(canonical);
      found != builtinClassTypespecs.end())
    return found->second;
  Operation *source = builtinClassSources.lookup(canonical);
  FlatSymbolRefAttr owner =
      source ? ownerAnchorFor(source->getParentOp()) : FlatSymbolRefAttr{};
  if (!source || !owner) {
    // Legacy authored normalized IR may contain builtin types without the
    // source std package. Retain its existing semantic-only representation;
    // normal frontend inventory must provide the exact standard declaration.
    if (requireSource || hasStandardPackage) {
      emitError(getSemanticLocation(use))
          << "VPI builtin class has no preserved source type or package";
      invalid = true;
    }
    return {};
  }
  std::string symbolName =
      "__talos_vpi_builtin_class_" + std::to_string(nextTypespecId);
  auto declaration = sim::SimVPITypespecDeclOp::create(
      builder, getSemanticLocation(source), symbolName, nextTypespecId++,
      scopes.lookup(source), owner, getHierarchyName(source),
      getDebugName(source), canonical, sim::VPITypespecOrigin::BuiltinClass,
      IntegerAttr{}, TypeAttr{}, IntegerAttr{});
  retainClassLocalName(source, declaration);
  if (canonical.getKind() == sim::VPITypeKind::Mailbox) {
    // Reuse the exact layout already normalized for the retained source
    // specialization. The semantic root deliberately strips typedef aliases;
    // storage offsets and tracing instead come from the executable type.
    auto normalized = queryNormalizedSemanticType(source);
    auto mailbox = succeeded(normalized)
                       ? dyn_cast<sim::MailboxType>(*normalized)
                       : sim::MailboxType{};
    if (!mailbox) {
      emitError(getSemanticLocation(source))
          << "canonical mailbox has no normalized source message layout";
      invalid = true;
      return {};
    }
    declaration.setMessageTypeAttr(TypeAttr::get(mailbox.getElementType()));
  }
  auto reference = FlatSymbolRefAttr::get(declaration.getSymNameAttr());
  builtinClassTypespecs[canonical] = reference;
  // Builtin specializations retain their own effective formal parameters.
  // In particular mailbox::T denotes the actual source type assignment,
  // including typedef spelling (37.28 detail 2); the canonical class identity
  // above deliberately has a separate alias-free semantic root.
  uint64_t ordinal = 0;
  for (Operation *child : getChildren(source)) {
    auto parameter = dyn_cast<semantic::SVTypeParameterSymbolOp>(child);
    if (!parameter)
      continue;
    auto type = parameter.getSemanticType();
    auto payload =
        type ? makeVPITypeSemantics(*type, getSemanticLocation(parameter),
                                    typedefLayersFor(parameter), parameter)
             : FailureOr<sim::VPITypeSemanticsAttr>(failure());
    if (failed(payload)) {
      parameter.emitOpError(
          "builtin type parameter has no preserved effective source type");
      invalid = true;
      continue;
    }
    std::string parameterName =
        "__talos_vpi_anchor_" + std::to_string(nextSyntheticInventoryId);
    auto anchor = sim::SimVPIObjectAnchorOp::create(
        builder, getSemanticLocation(parameter), parameterName,
        nextSyntheticInventoryId++,
        static_cast<uint32_t>(VPIKind::TypeParameter), scopes.lookup(source),
        reference, ordinal++,
        builder.getStringAttr(getHierarchyName(parameter)),
        builder.getStringAttr(getDebugName(parameter)), UnitAttr{},
        sim::VPIObjectBackingAttr{}, DenseI64ArrayAttr{}, DenseI64ArrayAttr{},
        DenseI64ArrayAttr{}, DenseI64ArrayAttr{}, IntegerAttr{}, *payload,
        sim::FrozenConstantAttr{}, UnitAttr{}, FlatSymbolRefAttr{}, UnitAttr{},
        StringAttr{}, UnitAttr{});
    if (auto identity = parameter->getAttrOfType<IntegerAttr>(
            vpiSourceTypeIdentityAttrName))
      sim::set<sim::metadata::VpiSourceTypeIdentity>(anchor, identity);
    if (sim::VPIPropertySetAttr properties =
            identityProperties(parameter, VPIKind::TypeParameter))
      anchor->setAttr("vpi_properties", properties);
  }
  return reference;
}

FailureOr<llvm::StringMap<DescriptorInfo>> DesignDescriptorMaterializer::run() {
  OpBuilder::InsertionGuard insertionGuard(builder);
  builder.setInsertionPointToEnd(&design.getBody().front());
  collectDefinitionKinds();
  collectArrayShapes();
  collectAnchorSources();
  if (failed(prepareAnchorTables()))
    return failure();
  nameClassSymbols();
  emitAnchorDeclarations();
  if (failed(planDefinitionMembers()))
    return failure();
  planScopeOwnedStatements();
  resolveSemanticReferences();
  if (failed(completeAnchorTypes()))
    return failure();
  if (failed(specializeDefinitionInstances()))
    return failure();
  if (failed(materializeDefinitionDefaults()))
    return failure();
  emitNettypeAndAliasTypespecs();
  emitClassAndBuiltinTypespecs();
  emitParameterAndClassRelations();
  emitInterfaceTypespecs();
  if (failed(emitEnumTypespecsAndImports()))
    return failure();
  emitDescriptors();
  emitClassPropertyBindings();
  emitRandModesAndAliasDescriptors();
  emitInterfaceAliasesAndPortRelations();
  emitDeclaredNets();
  if (failed(recordCastTypesAndProviders()))
    return failure();
  if (failed(emitClockingDefparamsAndPortConnections()))
    return failure();
  if (failed(emitInstanceMemberRelations()))
    return failure();
  emitStatementAndTerminalRelations();
  freezeProceduralTypespecs();
  if (invalid)
    return failure();
  return std::move(descriptors);
}

FailureOr<llvm::StringMap<DescriptorInfo>> materializeDesignDescriptors(
    ModuleOp module, sim::SimDesignOp design,
    semantic::SVRootSymbolOp semanticRoot,
    const PreparedPortAliases &portAliases,
    const PreparedScopeDeclarations &scopes,
    const PreparedClassDeclarations &classes, uint64_t designPrecisionFs,
    bool preserveVPIMethodBindings, bool preserveVPIBoxBindings,
    PreparedScopedDeclarations &scopedDeclarations,
    PreparedConcurrentAssertions &assertions,
    llvm::DenseMap<Operation *, FlatSymbolRefAttr> &primitiveTerminals,
    OpBuilder &builder) {
  return DesignDescriptorMaterializer(
             module, design, semanticRoot, portAliases, scopes, classes,
             designPrecisionFs, preserveVPIMethodBindings,
             preserveVPIBoxBindings, scopedDeclarations, assertions,
             primitiveTerminals, builder)
      .run();
}

} // namespace talos::simlowering
