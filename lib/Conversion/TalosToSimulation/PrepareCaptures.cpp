//===- PrepareCaptures.cpp - Code-unit capture analysis ------------------===//

#include "PrepareCaptures.h"

#include "Detail.h"
#include "LoopWindows.h"
#include "PrepareTopology.h"

#include "talos/Analysis/NativeStorageLayout.h"
#include "talos/Analysis/SourceAssignmentAnalysis.h"
#include "talos/Dialect/ForeachLoopMetadata.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"

#include "llvm/ADT/EquivalenceClasses.h"
#include "llvm/ADT/GraphTraits.h"
#include "llvm/ADT/SCCIterator.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/SmallSet.h"
#include "llvm/ADT/TypeSwitch.h"
#include "llvm/Support/Allocator.h"
#include "llvm/Support/raw_ostream.h"

#include <functional>
#include <limits>
#include <optional>
#include <tuple>

using namespace mlir;

namespace {
/// A code unit and those that it may call.
struct CallNode {
  Operation *unit = nullptr;
  SmallVector<CallNode *> callees;
};
} // namespace

template <> struct llvm::GraphTraits<CallNode *> {
  using NodeRef = CallNode *;
  using ChildIteratorType = SmallVectorImpl<CallNode *>::iterator;
  static NodeRef getEntryNode(CallNode *node) { return node; }
  static ChildIteratorType child_begin(NodeRef node) {
    return node->callees.begin();
  }
  static ChildIteratorType child_end(NodeRef node) {
    return node->callees.end();
  }
};

namespace talos::simlowering {

static bool containsNestedOperation(Operation *root, Operation *nested) {
  for (Operation *current = nested; current; current = current->getParentOp())
    if (current == root)
      return true;
  return false;
}

void freezeVirtualInterfaceReceiverMembers(
    Operation *expression, Operation *receiver, SymbolRefAttr reference,
    const llvm::StringMap<Operation *> &semanticSymbols, Builder &builder) {
  if (!expression || !receiver || !reference ||
      sim::has<sim::metadata::VirtualInterfaceReceiverMembers>(expression))
    return;
  auto typeAttr = receiver->getAttrOfType<TypeAttr>("semantic_type");
  auto receiverType =
      typeAttr ? dyn_cast<semantic::VirtualInterfaceType>(typeAttr.getValue())
               : semantic::VirtualInterfaceType{};
  if (!receiverType)
    return;
  auto target = semanticSymbols.find(reference.getLeafReference());
  if (target == semanticSymbols.end())
    return;

  SmallVector<std::pair<StringAttr, SymbolRefAttr>> reversedMembers;
  bool foundReceiver = false;
  // An instance is itself the last selection: its declared name does not say
  // which element of an instance array or which generate block it is in.
  Operation *innermost = isa<semantic::SVInstanceSymbolOp>(target->second)
                             ? target->second
                             : target->second->getParentOp();
  for (Operation *cursor = innermost; cursor; cursor = cursor->getParentOp()) {
    if (auto body = dyn_cast<semantic::SVInstanceBodySymbolOp>(cursor)) {
      if (body->getAttrOfType<SymbolRefAttr>("virtual_interface_identity") ==
          receiverType.getInterfaceName()) {
        foundReceiver = true;
        break;
      }
      continue;
    }
    auto instance = dyn_cast<semantic::SVInstanceSymbolOp>(cursor);
    if (!instance)
      continue;
    semantic::SVInstanceBodySymbolOp body;
    for (Operation *child : getChildren(instance))
      if ((body = dyn_cast<semantic::SVInstanceBodySymbolOp>(child)))
        break;
    auto identity =
        body ? body->getAttrOfType<SymbolRefAttr>("virtual_interface_identity")
             : SymbolRefAttr{};
    if (identity)
      reversedMembers.push_back(
          {builder.getStringAttr(getInstanceMemberPath(instance)), identity});
  }
  if (!foundReceiver || reversedMembers.empty())
    return;

  SmallVector<Attribute> members;
  members.reserve(reversedMembers.size());
  for (auto [member, identity] : llvm::reverse(reversedMembers))
    members.push_back(sim::VirtualInterfaceMemberAttr::get(builder.getContext(),
                                                           member, identity));
  sim::set<sim::metadata::VirtualInterfaceReceiverMembers>(
      expression, builder.getArrayAttr(members));
}

std::optional<std::string>
getVirtualInterfaceKey(semantic::SVMemberAccessExpressionOp access,
                       StringRef member) {
  SmallVector<Operation *> children = getChildren(access);
  auto receiverType =
      children.empty()
          ? TypeAttr{}
          : children.front()->getAttrOfType<TypeAttr>("semantic_type");
  auto interface =
      receiverType
          ? dyn_cast<semantic::VirtualInterfaceType>(receiverType.getValue())
          : semantic::VirtualInterfaceType{};
  auto resultType = access->getAttrOfType<TypeAttr>("semantic_type");
  if (!interface || (resultType && isa<semantic::VirtualInterfaceType>(
                                       resultType.getValue())))
    return std::nullopt;
  // A member of an interface instantiated in the selected one is named by
  // the innermost interface.
  Attribute identity = interface.getInterfaceName();
  if (auto members =
          sim::get<sim::metadata::VirtualInterfaceReceiverMembers>(access);
      members && !members.empty())
    identity =
        cast<sim::VirtualInterfaceMemberAttr>(members[members.size() - 1])
            .getInterface();
  std::string key;
  llvm::raw_string_ostream stream(key);
  stream << identity << "\n" << member;
  return key;
}

/// The interface and member that a member access through a virtual interface
/// handle names, or none for any other expression, a clocking member, or a
/// nested interface instance.
static std::optional<std::string>
getVirtualInterfaceMemberKey(Operation *operation) {
  auto access = dyn_cast<semantic::SVMemberAccessExpressionOp>(operation);
  if (!access || access->hasAttr("virtual_interface_clocking") ||
      access->hasAttr("virtual_interface_clocking_block_event"))
    return std::nullopt;
  auto member = access->getAttrOfType<StringAttr>("member_name");
  if (!member)
    return std::nullopt;
  return getVirtualInterfaceKey(access, member.getValue());
}

std::optional<std::string>
getVirtualInterfaceClockingSampleKey(Operation *operation) {
  auto access = dyn_cast<semantic::SVMemberAccessExpressionOp>(operation);
  if (!access || !access->hasAttr("virtual_interface_clocking"))
    return std::nullopt;
  auto direction = access->getAttrOfType<semantic::SVArgumentDirectionAttr>(
      "virtual_interface_access_direction");
  auto block =
      access->getAttrOfType<StringAttr>("virtual_interface_clocking_block");
  auto member = access->getAttrOfType<StringAttr>("member_name");
  if (!direction ||
      direction.getValue() == semantic::SVArgumentDirection::Out || !block ||
      !member)
    return std::nullopt;
  return getVirtualInterfaceKey(
      access, getClockingSampleMember(block.getValue(), member.getValue()));
}

/// Whether an expression below a read of a clocking variable is one of its
/// clocking block, which the block evaluates in its own scope and not in that
/// of the read (IEEE 1800-2023 14.3).
static bool isClockingBlockExpression(Operation *expression) {
  for (Operation *parent = expression->getParentOp(); parent;
       expression = parent, parent = parent->getParentOp()) {
    if (parent->hasAttr(clockingVariableAttrName))
      return true;
    if (parent->hasAttr("virtual_interface_clocking"))
      return getChildren(parent).front() != expression;
    if (isa<semantic::SVSubroutineSymbolOp>(parent))
      return false;
  }
  return false;
}

static bool isStorageBaseUse(Operation *lvalue, Operation *reference) {
  if (lvalue == reference)
    return isa<semantic::SVNamedValueExpressionOp,
               semantic::SVHierarchicalValueExpressionOp>(lvalue) ||
           sim::has<sim::metadata::StaticClassProperty>(lvalue) ||
           getVirtualInterfaceMemberKey(lvalue).has_value();
  // A static class property selected through an object expression is its own
  // storage root. The object qualifier is evaluated, but is neither read as
  // the property's value nor written by an assignment to the property.
  if (sim::has<sim::metadata::StaticClassProperty>(lvalue))
    return false;
  // So is a member reached through a virtual interface handle (IEEE
  // 1800-2023 25.9): the handle is read to select the instance, and is not
  // written by an assignment to the member.
  if (getVirtualInterfaceMemberKey(lvalue))
    return false;
  SmallVector<Operation *> children = getChildren(lvalue);
  // The first operand selects the interface instance. The expanded
  // expression is the destination of the write (25.5.4).
  if (isModportAccess(lvalue))
    return !children.empty() && isStorageBaseUse(children.back(), reference);
  if (isa<semantic::SVMemberAccessExpressionOp,
          semantic::SVElementSelectExpressionOp,
          semantic::SVRangeSelectExpressionOp>(lvalue))
    return !children.empty() &&
           containsNestedOperation(children.front(), reference) &&
           isStorageBaseUse(children.front(), reference);
  if (auto stream =
          dyn_cast<semantic::SVStreamingConcatenationExpressionOp>(lvalue)) {
    // The stream elements are destinations. Their with ranges are inputs
    // (11.4.14.3).
    size_t index = 0;
    for (int64_t with : stream.getStreamWithFlags()) {
      if (index >= children.size())
        return false;
      Operation *element = children[index];
      if (containsNestedOperation(element, reference))
        return isStorageBaseUse(element, reference);
      index += with ? 2 : 1;
    }
    return false;
  }
  if (isa<semantic::SVConcatenationExpressionOp,
          semantic::SVSimpleAssignmentPatternExpressionOp>(lvalue))
    return llvm::any_of(children, [&](Operation *child) {
      return containsNestedOperation(child, reference) &&
             isStorageBaseUse(getPatternOperand(child), reference);
    });
  return false;
}

/// Whether a use only stores to its storage. An actual of an inout formal is
/// an argument assignment too, but the formal copies it in (IEEE 1800-2023
/// 13.5.1), which `copiesIn` tells. A trigger of an event does not read its
/// triggered state (15.5.1).
static bool isWriteOnlyReferenceUse(
    Operation *reference,
    llvm::function_ref<bool(semantic::SVAssignmentExpressionOp)> copiesIn) {
  for (Operation *ancestor = reference->getParentOp(); ancestor;
       ancestor = ancestor->getParentOp()) {
    if (isa<semantic::SVEventTriggerStatementOp>(ancestor)) {
      Operation *event = getChildren(ancestor).front();
      return containsNestedOperation(event, reference) &&
             isStorageBaseUse(event, reference);
    }
    auto assignment = dyn_cast<semantic::SVAssignmentExpressionOp>(ancestor);
    if (!assignment)
      continue;
    if (assignment.getOperatorKind() || copiesIn(assignment))
      return false;
    SmallVector<Operation *> children = getChildren(assignment);
    size_t destinationIndex = assignment.getHasTimingControl() ? 1u : 0u;
    return destinationIndex < children.size() &&
           containsNestedOperation(children[destinationIndex], reference) &&
           isStorageBaseUse(children[destinationIndex], reference);
  }
  return false;
}

static bool isWrittenReferenceUse(Operation *reference) {
  if (isa<semantic::SVVariableDeclStatementOp>(reference))
    return !getChildren(reference).empty();
  for (Operation *ancestor = reference->getParentOp(); ancestor;
       ancestor = ancestor->getParentOp()) {
    if (Operation *receiver = getMutatedReceiver(ancestor);
        receiver && containsNestedOperation(receiver, reference))
      return isStorageBaseUse(receiver, reference);
    if (auto assignment =
            dyn_cast<semantic::SVAssignmentExpressionOp>(ancestor)) {
      SmallVector<Operation *> children = getChildren(assignment);
      size_t destinationIndex = assignment.getHasTimingControl() ? 1u : 0u;
      return destinationIndex < children.size() &&
             containsNestedOperation(children[destinationIndex], reference) &&
             isStorageBaseUse(children[destinationIndex], reference);
    }
    if (auto unary = dyn_cast<semantic::SVUnaryExpressionOp>(ancestor)) {
      using Unary = semantic::SVUnaryOperator;
      Unary kind = unary.getOperatorKind();
      if (kind != Unary::Preincrement && kind != Unary::Predecrement &&
          kind != Unary::Postincrement && kind != Unary::Postdecrement)
        continue;
      SmallVector<Operation *> children = getChildren(unary);
      return children.size() == 1 &&
             containsNestedOperation(children.front(), reference) &&
             isStorageBaseUse(children.front(), reference);
    }
  }
  return false;
}

/// Whether the property of an object that `property` names, or a part of it, is
/// the target of a write. `writesActual` tells whether a call may write the
/// storage that an argument names.
static bool mayWriteProperty(
    Operation *property,
    llvm::function_ref<bool(semantic::SVCallExpressionOp)> writesActual) {
  Operation *target = property;
  for (Operation *parent = target->getParentOp(); parent;
       target = parent, parent = parent->getParentOp()) {
    if (getMutatedReceiver(parent) == target)
      return true;
    SmallVector<Operation *> children = getChildren(parent);
    if (auto call = dyn_cast<semantic::SVCallExpressionOp>(parent))
      return writesActual(call);
    if (auto assignment = dyn_cast<semantic::SVAssignmentExpressionOp>(parent))
      return target == children[assignment.getHasTimingControl() ? 1 : 0];
    if (auto unary = dyn_cast<semantic::SVUnaryExpressionOp>(parent)) {
      using Unary = semantic::SVUnaryOperator;
      Unary kind = unary.getOperatorKind();
      return kind == Unary::Preincrement || kind == Unary::Predecrement ||
             kind == Unary::Postincrement || kind == Unary::Postdecrement;
    }
    if (isa<semantic::SVMemberAccessExpressionOp>(parent)) {
      // A handle is read to select the object or instance of the member.
      auto type = target->getAttrOfType<TypeAttr>("semantic_type");
      if (!type ||
          isa<semantic::ClassHandleType, semantic::VirtualInterfaceType>(
              type.getValue()))
        return false;
    } else if (isa<semantic::SVElementSelectExpressionOp,
                   semantic::SVRangeSelectExpressionOp>(parent)) {
      if (children.front() != target)
        return false;
    } else if (auto stream =
                   dyn_cast<semantic::SVStreamingConcatenationExpressionOp>(
                       parent)) {
      // The elements of an unpacking stream are destinations. A with
      // expression only selects the elements (11.4.14.3).
      size_t index = 0;
      for (int64_t with : stream.getStreamWithFlags()) {
        if (index < children.size() && children[index] == target)
          break;
        index += with ? 2 : 1;
      }
      if (index >= children.size())
        return false;
    } else if (!isa<semantic::SVConcatenationExpressionOp,
                    semantic::SVSimpleAssignmentPatternExpressionOp,
                    semantic::SVStructuredAssignmentPatternExpressionOp,
                    semantic::SVReplicatedAssignmentPatternExpressionOp>(
                   parent)) {
      return false;
    }
  }
  return false;
}

/// How much of its variable a written use names. A plain or concatenated
/// destination, or the receiver of a method that changes it, writes it whole.
/// An indexing select of it, or a field select of a struct or union, writes a
/// part: the one its constant indices name, a static prefix (IEEE 1800-2023
/// 11.5.3), or with a dynamic index any part. The
/// longest static prefix of a dynamic select is the variable, but the select
/// writes only an element of it, and a loop over constant bounds writes some
/// elements only. Other uses, such as a property reached through a class
/// handle, stay unclassified.
enum class WriteExtent { Unknown, Part, Whole };
static WriteExtent getWriteExtent(Operation *reference) {
  Operation *parent = reference->getParentOp();
  if (isa<semantic::SVVariableDeclStatementOp>(reference) ||
      isa_and_nonnull<semantic::SVAssignmentExpressionOp,
                      semantic::SVUnaryExpressionOp,
                      semantic::SVConcatenationExpressionOp>(parent) ||
      (parent && getMutatedReceiver(parent) == reference))
    return WriteExtent::Whole;
  if (isa_and_nonnull<semantic::SVMemberAccessExpressionOp>(parent)) {
    auto type = reference->getAttrOfType<TypeAttr>("semantic_type");
    if (!type || !isa<semantic::SourceAggregateType>(type.getValue()))
      return WriteExtent::Unknown;
  } else if (!isa_and_nonnull<semantic::SVElementSelectExpressionOp,
                              semantic::SVRangeSelectExpressionOp>(parent)) {
    return WriteExtent::Unknown;
  }
  SmallVector<Operation *> children = getChildren(parent);
  if (children.empty() || children.front() != reference)
    return WriteExtent::Unknown;
  return WriteExtent::Part;
}

/// Whether a value of `type` is or holds in place a dynamic array, queue or
/// associative array, as an element or member of fixed unpacked storage.
static bool holdsContainer(Type type) {
  if (isa<semantic::QueueType, semantic::DynArrayType,
          semantic::AssocArrayType>(type))
    return true;
  if (auto array = dyn_cast<semantic::RangedUnpackedArrayType>(type))
    return holdsContainer(array.getElementType());
  auto aggregate = dyn_cast<semantic::SourceAggregateType>(type);
  if (!aggregate || aggregate.getIsPacked())
    return false;
  return llvm::any_of(aggregate.getFields(), [](Attribute attribute) {
    auto field = dyn_cast<DictionaryAttr>(attribute);
    auto fieldType = field ? field.getAs<TypeAttr>("type") : TypeAttr{};
    return fieldType && holdsContainer(fieldType.getValue());
  });
}

/// Whether a read use may read the contents of a dynamic array, queue or
/// associative array, which change in place: the selects it is the base of
/// pass through one, or end at a value that is or holds one.
static bool isContainerReadUse(Operation *reference) {
  for (Operation *value = reference;;) {
    auto type = value->getAttrOfType<TypeAttr>("semantic_type");
    if (!type)
      return true;
    if (isa<semantic::QueueType, semantic::DynArrayType,
            semantic::AssocArrayType>(type.getValue()))
      return true;
    Operation *parent = value->getParentOp();
    if (!isa_and_nonnull<semantic::SVMemberAccessExpressionOp,
                         semantic::SVElementSelectExpressionOp,
                         semantic::SVRangeSelectExpressionOp>(parent) ||
        getChildren(parent).front() != value)
      return holdsContainer(type.getValue());
    value = parent;
  }
}

/// Whether a written use is the destination of a nonblocking assignment. The
/// writer is the nearest assignment, increment or method that changes its
/// receiver, as in isWrittenReferenceUse.
static bool isNonblockingWriteUse(Operation *reference) {
  for (Operation *ancestor = reference->getParentOp(); ancestor;
       ancestor = ancestor->getParentOp()) {
    if (getMutatedReceiver(ancestor))
      return false;
    if (auto assignment =
            dyn_cast<semantic::SVAssignmentExpressionOp>(ancestor))
      return assignment.getAssignmentKind() ==
             semantic::SVAssignmentKind::Nonblocking;
    if (auto unary = dyn_cast<semantic::SVUnaryExpressionOp>(ancestor)) {
      using Unary = semantic::SVUnaryOperator;
      Unary kind = unary.getOperatorKind();
      if (kind == Unary::Preincrement || kind == Unary::Predecrement ||
          kind == Unary::Postincrement || kind == Unary::Postdecrement)
        return false;
    }
  }
  return false;
}

static bool isFixedForeachCollectionUse(Operation *reference) {
  for (Operation *ancestor = reference->getParentOp(); ancestor;
       ancestor = ancestor->getParentOp()) {
    auto foreach = dyn_cast<semantic::SVForeachLoopStatementOp>(ancestor);
    if (!foreach)
      continue;
    SmallVector<Operation *> children = getChildren(foreach);
    if (children.size() != 2 ||
        !containsNestedOperation(children.front(), reference) ||
        foreach_metadata::hasRuntimeDimension(foreach.getLoopDimensions()))
      return false;
    // A fixed array needs no load, but its selectors still run (12.7.3).
    return llvm::none_of(getEffectfulSelectors(children.front()),
                         [&](Operation *operand) {
                           return containsNestedOperation(operand, reference);
                         });
  }
  return false;
}

static bool
markForeachIteratorObserverCapture(Operation *use, Operation *iterator,
                                   SymbolTableCollection &sourceSymbols) {
  ModuleOp module = use->getParentOfType<ModuleOp>();
  for (Operation *parent = use; parent; parent = parent->getParentOp()) {
    auto foreach = dyn_cast<semantic::SVForeachLoopStatementOp>(parent);
    if (!foreach)
      continue;
    ArrayAttr loopDimensions = foreach.getLoopDimensions();
    for (auto [index, attribute] : llvm::enumerate(loopDimensions)) {
      auto dimension = dyn_cast<DictionaryAttr>(attribute);
      auto reference =
          dimension
              ? dimension.getAs<SymbolRefAttr>(foreach_metadata::iteratorSymbol)
              : SymbolRefAttr{};
      Operation *found =
          reference ? sourceSymbols.lookupSymbolIn(module, reference) : nullptr;
      if (found != iterator)
        continue;
      if (dimension.contains(
              sim::metadata::ForeachIteratorObserverCapture::getNameStr()))
        return true;
      SmallVector<Attribute> dimensions(loopDimensions.begin(),
                                        loopDimensions.end());
      NamedAttrList rewritten(dimension);
      rewritten.set(sim::metadata::ForeachIteratorObserverCapture::getNameStr(),
                    UnitAttr::get(foreach.getContext()));
      dimensions[index] =
          DictionaryAttr::get(foreach.getContext(), rewritten.getAttrs());
      foreach
        ->setAttr("loop_dimensions",
                  ArrayAttr::get(foreach.getContext(), dimensions));
      return true;
    }
  }
  return false;
}

static semantic::SVSubroutineSymbolOp getOwningSubroutine(Operation *nested) {
  for (Operation *parent = nested ? nested->getParentOp() : nullptr; parent;
       parent = parent->getParentOp())
    if (auto subroutine = dyn_cast<semantic::SVSubroutineSymbolOp>(parent))
      return subroutine;
  return {};
}

/// Whether a force or a procedural continuous assignment holds the variable
/// that `reference` names, or follows it (IEEE 1800-2023 10.6).
static bool isProceduralContinuousUse(Operation *reference) {
  return reference
             ->getParentOfType<semantic::SVProceduralAssignStatementOp>() !=
         nullptr;
}

/// Whether `reference` names a handle and the expression around it the object,
/// so that a write of the object reads the handle.
static bool selectsThroughHandle(Operation *reference) {
  for (Operation *base = reference;
       isa_and_nonnull<semantic::SVMemberAccessExpressionOp,
                       semantic::SVElementSelectExpressionOp>(
           base->getParentOp());
       base = base->getParentOp()) {
    std::optional<Type> type = queryNormalizedSemanticType(base);
    if (type && isa<sim::ClassHandleType>(*type))
      return true;
  }
  return false;
}

/// Function locals can be represented by values or references. Their
/// lifetime decides whether a write survives the call (13.4.1, 13.4.2).
static bool isPrivateFunctionVariable(Operation *symbol, Operation *owner) {
  auto variable = dyn_cast_or_null<semantic::SVVariableSymbolOp>(symbol);
  return variable &&
         variable.getLifetime() == semantic::SVVariableLifetime::Automatic &&
         !isStaticReturnVariable(variable) &&
         getOwningSubroutine(variable) == owner;
}

/// Follow only the base of a select. Indices in h[i].x are independent reads.
static bool namesClassReceiver(Operation *reference) {
  for (Operation *base = reference;; base = base->getParentOp()) {
    if (auto type = base->getAttrOfType<TypeAttr>("semantic_type"))
      if (isa<semantic::VirtualInterfaceType>(type.getValue()))
        return false;
    if (isClassReceiver(base))
      return true;
    Operation *parent = base->getParentOp();
    if (!isa_and_nonnull<semantic::SVMemberAccessExpressionOp,
                         semantic::SVElementSelectExpressionOp,
                         semantic::SVRangeSelectExpressionOp>(parent) ||
        getChildren(parent).front() != base)
      return false;
  }
}

static bool copiesOut(Operation *formal) {
  auto direction =
      cast<semantic::SVFormalArgumentSymbolOp>(formal).getDirection();
  return direction == semantic::SVArgumentDirection::Out ||
         direction == semantic::SVArgumentDirection::InOut;
}

/// Those of `roots`, and the units that they call, that a call can enter again
/// before it returns.
static llvm::DenseSet<Operation *> findRecursiveUnits(
    ArrayRef<Operation *> roots,
    const llvm::DenseMap<Operation *, SmallVector<Operation *>> &callEdges,
    ArrayRef<std::pair<Operation *, Operation *>> overrides,
    const llvm::DenseSet<Operation *> &mayRunForeignCode,
    ArrayRef<PreparedUnit> units) {
  llvm::SpecificBumpPtrAllocator<CallNode> allocator;
  llvm::DenseMap<Operation *, CallNode *> nodes;
  auto getNode = [&](Operation *unit) {
    CallNode *&node = nodes[unit];
    if (!node)
      node = new (allocator.Allocate()) CallNode{unit, {}};
    return node;
  };
  for (const auto &edge : callEdges) {
    CallNode *caller = getNode(edge.first);
    for (Operation *callee : edge.second)
      caller->callees.push_back(getNode(callee));
  }
  // A call of a virtual method may run one that overrides it (8.20).
  for (auto [method, overridden] : overrides)
    getNode(overridden)->callees.push_back(getNode(method));
  // Foreign code may call each exported subroutine (35.7).
  CallNode foreign, entry;
  for (const PreparedUnit &unit : units)
    if (unit.source->hasAttr("dpi_export_c_identifier"))
      foreign.callees.push_back(getNode(unit.source));
  for (Operation *unit : mayRunForeignCode)
    getNode(unit)->callees.push_back(&foreign);
  for (Operation *root : roots)
    entry.callees.push_back(getNode(root));
  llvm::DenseSet<Operation *> recursive;
  for (auto cycle = llvm::scc_begin(&entry); !cycle.isAtEnd(); ++cycle)
    if (cycle.hasCycle())
      for (CallNode *node : *cycle)
        recursive.insert(node->unit);
  return recursive;
}

/// The truth value of a condition that elaboration folded (IEEE
/// 1800-2023 12.4).
static std::optional<bool> getConstantTruth(Operation *condition) {
  std::optional<StringRef> spelling = getConstantSpelling(condition);
  auto type = condition->getAttrOfType<TypeAttr>("semantic_type");
  std::optional<uint64_t> width =
      spelling && type ? getSemanticPackedWidth(type.getValue()) : std::nullopt;
  if (!width || *width > std::numeric_limits<unsigned>::max())
    return std::nullopt;
  FailureOr<ParsedConstant> parsed = parseSVInteger(
      *spelling, unsigned(*width), getSemanticLocation(condition));
  if (failed(parsed))
    return std::nullopt;
  return !(parsed->value & ~parsed->unknown).isZero();
}

/// Adds the bits of a value of `type` at `offset` that hold data: a member or
/// element, but not the bits that only align the next one (IEEE 1800-2023
/// 7.2.1). Returns false if there are too many separate parts.
static bool collectDataBits(
    Type type, uint64_t offset,
    SmallVectorImpl<analysis::SourceAssignmentAnalysis::Range> &data) {
  using Range = analysis::SourceAssignmentAnalysis::Range;
  auto add = [&](uint64_t low, uint64_t end) {
    if (!data.empty() && data.back().second == low)
      data.back().second = end;
    else
      data.push_back({low, end});
    return data.size() <= 1024;
  };
  auto unionType = dyn_cast<sim::UnpackedUnionType>(type);
  if (isa<sim::UnpackedStructType>(type) ||
      (unionType && !unionType.getIsTagged())) {
    for (unsigned i = 0, e = sim::getAggregateNumElements(type); i != e; ++i) {
      auto part = sim::getAggregateProvenanceSubelement(type, i);
      if (!part || !collectDataBits(sim::getAggregateElementType(type, i),
                                    offset + part->first, data))
        return false;
    }
    return true;
  }
  std::optional<uint64_t> width = sim::getElementStorageSpan(type);
  if (!width)
    return false;
  if (isa<sim::UnpackedArrayType>(type)) {
    SmallVector<Range> element;
    unsigned count = sim::getAggregateNumElements(type);
    if (!count ||
        !collectDataBits(sim::getAggregateElementType(type, 0), 0, element))
      return false;
    uint64_t stride = *width / count;
    // An array of elements without padding is one part.
    if (element.size() == 1 && element[0] == Range(0, stride))
      return add(offset, offset + *width);
    for (unsigned i = 0; i != count; ++i) {
      auto part = sim::getAggregateProvenanceSubelement(type, i);
      if (!part)
        return false;
      for (auto [low, end] : element)
        if (!add(offset + part->first + low, offset + part->first + end))
          return false;
    }
    return true;
  }
  return add(offset, offset + *width);
}

/// The bits of a variable of `type` with `width` bits that hold no data.
static SmallVector<analysis::SourceAssignmentAnalysis::Range, 0>
getPadding(Type type, uint64_t width) {
  SmallVector<analysis::SourceAssignmentAnalysis::Range, 0> padding;
  if (!isa<sim::UnpackedStructType, sim::UnpackedArrayType,
           sim::UnpackedUnionType>(type))
    return padding;
  SmallVector<analysis::SourceAssignmentAnalysis::Range> data;
  if (!collectDataBits(type, 0, data))
    return padding;
  llvm::sort(data);
  uint64_t end = 0;
  for (auto [low, high] : data) {
    if (low > end)
      padding.push_back({end, low});
    end = std::max(end, high);
  }
  if (end < width)
    padding.push_back({end, width});
  return padding;
}

/// Adds to `retained` the arguments of the static function `subroutine` that
/// can still have the value that an earlier call left in them where the body
/// reads them or the return copies them out: an output that some path does not
/// write, and with `recursive`, for a function that can call itself, also any
/// other argument named after that call (IEEE 1800-2023 6.21, 13.4.2).
static void
collectRetainedFormals(
    Operation *subroutine, bool recursive,
    llvm::function_ref<bool(Operation *)> isWriteOnly,
    llvm::function_ref<bool(Operation *)> isInputCallArgument,
    bool optimizePartialOutputs, llvm::DenseSet<Operation *> &retained) {
  using Analysis = analysis::SourceAssignmentAnalysis;
  SmallVector<Operation *> formals;
  SmallVector<Analysis::Variable> variables;
  llvm::StringMap<unsigned> numbers;
  bool hasOutput = false;
  for (Operation *formal : getChildren(subroutine)) {
    if (!isStaticFormal(formal))
      continue;
    auto direction =
        cast<semantic::SVFormalArgumentSymbolOp>(formal).getDirection();
    bool isOutput = direction == semantic::SVArgumentDirection::Out;
    hasOutput |= isOutput;
    numbers.try_emplace(getHierarchyName(formal), formals.size());
    formals.push_back(formal);
    Analysis::Variable &variable = variables.emplace_back();
    variable.assignedAtEntry = !isOutput;
    variable.neededAtReturn = copiesOut(formal);
    if (std::optional<Type> type = queryNormalizedSemanticType(formal))
      if (auto width = sim::getElementStorageSpan(*type); width && *width) {
        variable.width = *width;
        if (optimizePartialOutputs)
          variable.padding = getPadding(*type, *width);
      }
  }
  if (!hasOutput && (!recursive || formals.empty()))
    return;

  SmallVector<Analysis::Access> accesses;
  LoopWindows loopWindows(subroutine, isInputCallArgument);
  SmallVector<Analysis::LoopWrite> loopWrites;
  SmallVector<LoopWindows::Coverage> windows;
  auto addLoopWrite = [&](unsigned variable, Operation *assignment,
                          LoopWindows::Coverage coverage) {
    // Two branches may assign the same interval in opposite orders. Only
    // assignments with the same loop nest, starting bit, per-loop strides and
    // width agree on each iteration tuple.
    Analysis::Range range{coverage.low, coverage.high + coverage.width};
    for (auto [write, window] : llvm::zip_equal(loopWrites, windows))
      if (write.variable == variable && window.loops == coverage.loops &&
          window.base == coverage.base && window.deltas == coverage.deltas &&
          window.width == coverage.width) {
        write.ops.push_back(assignment);
        return;
      }
    windows.push_back(coverage);
    loopWrites.push_back(
        {variable, {assignment}, std::move(coverage.loops), {range}});
  };
  llvm::DenseSet<Operation *> reentries;
  subroutine->walk<WalkOrder::PreOrder>([&](Operation *op) {
    // A default is evaluated by the call that omits the argument (13.5.3), and
    // a query of a fixed size evaluates nothing (20.6.2).
    if (isa<semantic::SVFormalArgumentSymbolOp>(op) ||
        isConstantSizeQueryCall(op))
      return WalkResult::skip();
    if (recursive) {
      auto call = dyn_cast<semantic::SVCallExpressionOp>(op);
      if (isa<semantic::SVNewClassExpressionOp,
              semantic::SVNewCovergroupExpressionOp>(op) ||
          (call && (!call.getIsSystemCall() || call.getIsUserSystemTask() ||
                    sim::has<sim::metadata::Randomize>(call))))
        reentries.insert(op);
    }
    auto binding = getBindingReference(op);
    auto path = op->getAttrOfType<StringAttr>("referenced_path");
    auto found = numbers.find(binding ? binding->path
                              : path  ? path.getValue()
                                      : StringRef{});
    if (found == numbers.end() ||
        (isa<semantic::SVVariableDeclStatementOp>(op) &&
         getChildren(op).empty()) ||
        isFixedForeachCollectionUse(op))
      return WalkResult::advance();
    // The part that the selects around it name.
    Analysis::Access access{op, found->second};
    uint64_t variableWidth = variables[access.variable].width;
    access.width = variableWidth;
    Operation *value = op;
    SmallVector<Operation *> selects;
    for (Operation *select = op->getParentOp();
         isa_and_nonnull<semantic::SVMemberAccessExpressionOp,
                         semantic::SVElementSelectExpressionOp,
                         semantic::SVRangeSelectExpressionOp>(select) &&
         getChildren(select).front() == value;
         value = select, select = select->getParentOp())
      selects.push_back(select);
    SmallVector<std::optional<SelectTypes>> selectTypes =
        llvm::map_to_vector(selects, getSelectTypes);
    bool exact = true;
    // Selects the bits of one more select. Returns whether they are known.
    auto narrow = [&](LoopWindows::BitWindow &bits, size_t i,
                      IndexEvaluator evaluate) {
      auto window =
          variableWidth == UINT64_MAX || !selectTypes[i]
              ? std::nullopt
              : getStaticSelectWindow(selects[i], *selectTypes[i], evaluate);
      if (!window || !window->second || window->first >= bits.second ||
          window->second > bits.second - window->first)
        return false;
      bits = {bits.first + window->first, window->second};
      return true;
    };
    LoopWindows::BitWindow bits(0, variableWidth);
    for (size_t i = 0; i != selects.size(); ++i)
      if (!(exact = narrow(bits, i, getConstantIndex)))
        break;
    std::tie(access.low, access.width) = bits;
    Operation *target = value;
    while (isa<semantic::SVConcatenationExpressionOp>(target->getParentOp()))
      target = target->getParentOp();
    auto assignment =
        dyn_cast<semantic::SVAssignmentExpressionOp>(target->getParentOp());
    if (!isWriteOnly(op) || !assignment || selectsThroughHandle(op)) {
      accesses.push_back(access);
      // An inout actual and `+=` write it, too, but only after the read.
      return WalkResult::advance();
    }
    if (assignment.getHasTimingControl() ||
        assignment.getAssignmentKind() != semantic::SVAssignmentKind::Blocking)
      return WalkResult::advance();
    if (!exact) {
      if (!optimizePartialOutputs)
        return WalkResult::advance();
      auto coverage =
          loopWindows.get(selects.back(),
                          [&](IndexEvaluator evaluate)
                              -> std::optional<LoopWindows::BitWindow> {
                            LoopWindows::BitWindow bits(0, variableWidth);
                            for (size_t i = 0; i != selects.size(); ++i)
                              if (!narrow(bits, i, evaluate))
                                return std::nullopt;
                            return bits;
                          });
      if (coverage)
        addLoopWrite(access.variable, assignment, *coverage);
      return WalkResult::advance();
    }
    access.op = assignment;
    access.isWrite = true;
    accesses.push_back(access);
    return WalkResult::advance();
  });
  Analysis assignments(subroutine, variables, accesses, loopWrites, reentries,
                       getConstantTruth);
  for (auto [index, formal] : llvm::enumerate(formals))
    if (assignments.usesEarlierValue(index))
      retained.insert(formal);
}

/// The values that the return statements of `function` return. A return in a
/// production of a randsequence is not one of the function (IEEE 1800-2023
/// 18.17.6).
static SmallVector<Operation *> getReturnedValues(Operation *function) {
  SmallVector<Operation *> values;
  function->walk([&](semantic::SVReturnStatementOp statement) {
    if (!statement->getParentOfType<semantic::SVRandSeqProductionSymbolOp>())
      llvm::append_range(values, getChildren(statement));
  });
  return values;
}

/// A path that reaches the end without assigning the implicit result
/// returns the saved value (13.4.1, 13.4.2).
static bool returnsEarlierValue(Operation *function,
                                ArrayRef<Operation *> returned) {
  using Analysis = analysis::SourceAssignmentAnalysis;
  Analysis::Variable variable;
  variable.neededAtReturn = true;
  // The statement stores the value after it has evaluated all of it.
  SmallVector<Analysis::Access> accesses;
  for (Operation *value : returned)
    accesses.push_back({value, /*variable=*/0, /*isWrite=*/true});
  return Analysis(function, variable, accesses, /*loopWrites=*/{},
                  /*reentries=*/{}, getConstantTruth)
      .usesEarlierValue(0);
}

/// Whether a display that runs at the end of the time slot, or of a later one,
/// reads `reference` (IEEE 1800-2023 21.2.2, 21.2.3).
static bool isPostponedDisplayUse(Operation *reference) {
  for (Operation *parent = reference->getParentOp(); parent;
       parent = parent->getParentOp())
    if (auto call = dyn_cast<semantic::SVCallExpressionOp>(parent);
        call && call.getIsSystemCall()) {
      StringRef name = call.getCalleeName();
      if (name.starts_with("$strobe") || name.starts_with("$fstrobe") ||
          name.starts_with("$monitor") || name.starts_with("$fmonitor"))
        return true;
    }
  return false;
}

static bool isRandSequenceFormal(Operation *operation) {
  return isa_and_nonnull<semantic::SVFormalArgumentSymbolOp>(operation) &&
         operation->getParentOfType<semantic::SVRandSeqProductionSymbolOp>();
}

/// A non-ANSI subroutine port and the separate data declaration that gives it
/// a type declare a single object (IEEE 1800-2017 13.3). The declaration keeps
/// its own symbol, which the port names as its merged variable, so a reference
/// through it is a reference to the formal.
static semantic::SVFormalArgumentSymbolOp
getMergedFormalVariable(Operation *operation) {
  auto variable = dyn_cast_or_null<semantic::SVVariableSymbolOp>(operation);
  if (!variable)
    return {};
  auto subroutine = dyn_cast_or_null<semantic::SVSubroutineSymbolOp>(
      operation->getParentOp());
  if (!subroutine)
    return {};
  StringAttr name = variable.getSymNameAttr();
  for (Operation *sibling : getChildren(subroutine)) {
    auto formal = dyn_cast<semantic::SVFormalArgumentSymbolOp>(sibling);
    if (!formal)
      continue;
    if (SymbolRefAttr merged = formal.getMergedVariableSymbolAttr();
        merged && merged.getLeafReference() == name)
      return formal;
  }
  return {};
}

static SmallVector<semantic::SVFormalArgumentSymbolOp>
getFormals(Operation *subroutine) {
  SmallVector<semantic::SVFormalArgumentSymbolOp> formals;
  for (Operation *child : getChildren(subroutine))
    if (auto formal = dyn_cast<semantic::SVFormalArgumentSymbolOp>(child))
      formals.push_back(formal);
  return formals;
}

/// The names of what can refer to 2-state bits whose storage holds X or Z bits:
/// a part of an untagged union with 4-state members (IEEE 1800-2023 6.11.2,
/// 7.3). These are the modport ports `ports`, which name such a part (25.5.4),
/// and the ref arguments to which `calls` pass one, or another such argument
/// (13.5.2). An object can run a method for the one that it overrides.
static SmallVector<std::string> findUnknownBitReferences(
    ArrayRef<semantic::SVModportPortSymbolOp> ports,
    ArrayRef<semantic::SVCallExpressionOp> calls, const PreparedUnits &units,
    const llvm::StringMap<Operation *> &semanticSymbols,
    ArrayRef<std::pair<Operation *, Operation *>> overrides) {
  llvm::SetVector<Operation *> found(ports.begin(), ports.end());
  // The arguments that get their reference from another argument.
  llvm::DenseMap<Operation *, SmallVector<Operation *>> forwarded;
  auto forwardAll = [&](Operation *from, Operation *to) {
    for (auto [source, target] : llvm::zip(getFormals(from), getFormals(to)))
      if (target.getDirection() == semantic::SVArgumentDirection::Ref)
        forwarded[source].push_back(target);
  };
  for (semantic::SVCallExpressionOp call : calls) {
    SmallVector<Operation *> targets;
    for (const PreparedVirtualInterfaceCallee *candidate :
         units.resolveVirtualInterfaceCallees(call))
      targets.push_back(candidate->source);
    if (Operation *direct = units.resolveDirectCallee(call, semanticSymbols))
      targets.push_back(direct);
    for (Operation *target : targets) {
      SmallVector<semantic::SVFormalArgumentSymbolOp> formals =
          getFormals(target);
      SmallVector<Operation *> actuals = getChildren(call);
      // A call through a handle or a virtual interface lists it first.
      if (actuals.size() > formals.size())
        actuals.erase(actuals.begin(), actuals.end() - formals.size());
      for (auto [index, formal] : llvm::enumerate(formals)) {
        if (formal.getDirection() != semantic::SVArgumentDirection::Ref)
          continue;
        Operation *actual = index < actuals.size() ? actuals[index] : nullptr;
        if (!actual || isFourStateUnionPart(actual)) {
          found.insert(formal);
          continue;
        }
        while (isa<semantic::SVElementSelectExpressionOp,
                   semantic::SVRangeSelectExpressionOp,
                   semantic::SVMemberAccessExpressionOp>(actual) &&
               !getChildren(actual).empty())
          actual = getChildren(actual).front();
        if (auto reference =
                actual->getAttrOfType<SymbolRefAttr>("referenced_symbol"))
          if (auto passed =
                  dyn_cast_or_null<semantic::SVFormalArgumentSymbolOp>(
                      semanticSymbols.lookup(reference.getLeafReference())))
            forwarded[passed].push_back(formal);
      }
    }
  }
  if (found.empty())
    return {};
  for (auto [method, overridden] : overrides)
    forwardAll(overridden, method);
  for (const auto &aggregation : units.externForkJoinTargets)
    for (Operation *provider : aggregation.second)
      forwardAll(aggregation.first, provider);
  SmallVector<std::string> names;
  for (size_t index = 0; index != found.size(); ++index) {
    names.push_back(getHierarchyName(found[index]).str());
    for (Operation *target : forwarded.lookup(found[index]))
      found.insert(target);
  }
  return names;
}

FailureOr<PreparedCaptures>
analyzeCodeUnitCaptures(sim::SimDesignOp design, const PreparedUnits &units,
                        const llvm::StringMap<DescriptorInfo> &descriptors,
                        const llvm::StringMap<Operation *> &semanticSymbols,
                        ArrayRef<semantic::SVClassTypeOp> classSources,
                        const DumpVarsCoverage &dumpCoverage,
                        bool optimizePartialOutputs, bool vpiCanObserve) {
  bool invalid = false;
  PreparedCaptures result;
  PreparedUnits analysisUnits = units;
  SymbolTableCollection sourceSymbols;
  llvm::DenseMap<Operation *, Operation *> constructorSources;
  llvm::DenseMap<Operation *, SmallVector<Operation *>> constructorCode;
  llvm::StringMap<semantic::SVClassTypeOp> classesBySymbol;
  llvm::DenseMap<Type, semantic::SVCovergroupTypeOp> covergroupsByType;
  llvm::DenseMap<Type, SmallVector<semantic::SVCovergroupTypeOp>>
      derivedCovergroups;
  SmallVector<semantic::SVModportPortSymbolOp> unionPorts;
  for (const auto &entry : semanticSymbols)
    if (auto port = dyn_cast<semantic::SVModportPortSymbolOp>(entry.second)) {
      if (isFourStateUnionPart(getSingleRegionRoot(port.getBody())))
        unionPorts.push_back(port);
    } else if (auto covergroup =
                   dyn_cast<semantic::SVCovergroupTypeOp>(entry.second)) {
      covergroupsByType.try_emplace(covergroup.getSemanticType(), covergroup);
      if (auto base = cov::get<cov::BaseGroup>(covergroup))
        derivedCovergroups[base.getValue()].push_back(covergroup);
    }
  for (semantic::SVClassTypeOp classType : classSources) {
    auto handle =
        dyn_cast<semantic::ClassHandleType>(classType.getSemanticType());
    if (handle)
      classesBySymbol[handle.getClassName().getLeafReference()] = classType;

    Operation *constructor = nullptr;
    for (Operation *child : getChildren(classType)) {
      semantic::SVSubroutineSymbolOp method = getClassMethod(child);
      if (method && method.getIsConstructor().value_or(false)) {
        constructor = method;
        break;
      }
    }
    if (!constructor && !classType.getIsInterface())
      constructor = classType;
    if (constructor)
      constructorSources[classType] = constructor;

    for (Operation *child : getChildren(classType)) {
      // Instance-property initializers execute in the constructor, but Slang
      // keeps them on their declarations. Analyze each declaration as a
      // synthetic zero-time source so its direct and transitive captures can
      // participate in the same closure as ordinary code units. The same holds
      // for the call of the base constructor with the arguments of `extends`
      // (IEEE 1800-2023 8.17), which is a member of the class.
      auto property = dyn_cast<semantic::SVClassPropertySymbolOp>(child);
      if (property ? property.getLifetime() ==
                             semantic::SVVariableLifetime::Static ||
                         getChildren(property).empty()
                   : !isa<semantic::SVCallExpressionOp>(child))
        continue;
      constructorCode[classType].push_back(child);
      analysisUnits.units.push_back({child,
                                     0,
                                     sim::EntryKind::Function,
                                     {},
                                     {},
                                     {},
                                     ObserverResult::None});
    }
  }
  llvm::DenseMap<Operation *, llvm::StringSet<>> subroutineLocalDescriptors;
  auto &writtenDescriptors = result.writtenDescriptors;
  llvm::DenseSet<Operation *> writtenRefs;
  llvm::DenseMap<Operation *, SmallVector<Operation *>> resultAssignments;
  llvm::DenseSet<Operation *> observedResults;
  // Preserve a name for the delay diagnostic, even when an unnamed effect
  // reached the caller first.
  auto recordPublication = [&](Operation *source, StringRef name = {}) {
    auto [entry, inserted] =
        result.mayPublishSchedulerState.try_emplace(source, name);
    if (!inserted && entry->second.empty() && !name.empty()) {
      entry->second = name;
      return true;
    }
    return inserted;
  };
  // Display paths omit unnamed scopes. Count source declarations before any
  // use is cloned or rewritten, so two distinct automatic symbols cannot
  // collapse into one string-keyed executable binding.
  llvm::StringMap<Operation *> automaticPaths;
  llvm::SmallPtrSet<Operation *, 32> ambiguousAutomatics;
  llvm::SmallPtrSet<Operation *, 4> sourceModules;
  SmallVector<StringRef> reservedPaths;
  for (const auto &entry : descriptors)
    reservedPaths.push_back(entry.getKey());
  // An argument assignment whose formal is inout: the call reads the actual
  // before it writes it back (IEEE 1800-2023 13.5.1).
  auto copiesInOutActual = [&](semantic::SVAssignmentExpressionOp assignment) {
    auto call = dyn_cast_or_null<semantic::SVCallExpressionOp>(
        assignment->getParentOp());
    // The formal's value, converted to the actual's type if they differ.
    SmallVector<Operation *> sides = getChildren(assignment);
    Operation *formalValue = sides.size() == 2 ? sides[1] : nullptr;
    while (isa_and_nonnull<semantic::SVConversionExpressionOp>(formalValue)) {
      SmallVector<Operation *> operands = getChildren(formalValue);
      formalValue = operands.size() == 1 ? operands.front() : nullptr;
    }
    if (!call ||
        !isa_and_nonnull<semantic::SVEmptyArgumentExpressionOp>(formalValue))
      return false;
    Operation *callee = analysisUnits.resolveDirectCallee(call, semanticSymbols);
    if (!callee) {
      SmallVector<const PreparedVirtualInterfaceCallee *> candidates =
          analysisUnits.resolveVirtualInterfaceCallees(call);
      if (!candidates.empty())
        callee = candidates.front()->source;
    }
    auto subroutine = dyn_cast_or_null<semantic::SVSubroutineSymbolOp>(callee);
    if (!subroutine)
      return false;
    SmallVector<semantic::SVFormalArgumentSymbolOp> formals;
    for (Operation *child : getChildren(subroutine))
      if (auto formal = dyn_cast<semantic::SVFormalArgumentSymbolOp>(child))
        formals.push_back(formal);
    // A receiver precedes the actuals, which follow the formals' order.
    SmallVector<Operation *> actuals = getChildren(call);
    auto found = llvm::find(actuals, assignment.getOperation());
    if (actuals.size() < formals.size() || found == actuals.end())
      return false;
    size_t index = found - actuals.begin();
    size_t receivers = actuals.size() - formals.size();
    return index >= receivers && formals[index - receivers].getDirection() ==
                                     semantic::SVArgumentDirection::InOut;
  };
  auto isWriteOnly = [&](Operation *reference) {
    return isWriteOnlyReferenceUse(reference, copiesInOutActual);
  };
  // The key of an access through a virtual interface to a variable of a
  // subroutine of an interface.
  auto getInterfaceLocalKey =
      [](Operation *variable) -> std::optional<std::string> {
    auto body = getInterfaceLocalOwner(variable);
    if (!body)
      return std::nullopt;
    std::string key;
    llvm::raw_string_ostream(key)
        << body->getAttr("virtual_interface_identity") << "\n"
        << getInstanceMemberPath(variable);
    return key;
  };
  // The arguments of static subroutines by the path of their variable, for
  // the uses that name only the path.
  llvm::StringMap<Operation *> staticFormals;
  for (const PreparedUnit &unit : analysisUnits.units)
    if (isa<semantic::SVSubroutineSymbolOp>(unit.source))
      for (Operation *formal : getChildren(unit.source))
        if (isStaticFormal(formal))
          staticFormals[getHierarchyName(formal)] = formal;
  // Those of the subroutines of interfaces by the key of an access through a
  // virtual interface.
  llvm::StringMap<SmallVector<Operation *, 2>> interfaceFormals;
  for (const auto &entry : staticFormals)
    if (auto key = getInterfaceLocalKey(entry.second))
      interfaceFormals[*key].push_back(entry.second);
  // The return variables of the functions of interfaces by the same key.
  llvm::StringSet<> interfaceReturnVariables;
  for (const PreparedUnit &unit : analysisUnits.units) {
    auto function = dyn_cast<semantic::SVSubroutineSymbolOp>(unit.source);
    if (!function || !function.getReturnVariablePath())
      continue;
    for (Operation *variable : getChildren(function))
      if (getHierarchyName(variable) == *function.getReturnVariablePath())
        if (auto key = getInterfaceLocalKey(variable))
          interfaceReturnVariables.insert(*key);
  }
  // A use of such an argument by other code than the subroutine itself, which
  // includes a process or a postponed display that the subroutine starts.
  struct FormalUse {
    Operation *formal;
    Operation *use;
    Operation *unit;
    // Whether the use observes the value.
    bool observed;
    // Whether it is a process or a postponed display of the subroutine.
    bool own = false;
  };
  SmallVector<FormalUse> formalUses;
  for (const PreparedUnit &unit : analysisUnits.units) {
    auto module = unit.source->getParentOfType<ModuleOp>();
    if (!module || !sourceModules.insert(module).second)
      continue;
    module.walk([&](Operation *source) {
      StringRef path = getHierarchyName(source);
      if (!path.empty())
        reservedPaths.push_back(path);
      if (auto referenced =
              source->getAttrOfType<StringAttr>("referenced_path"))
        reservedPaths.push_back(referenced.getValue());
      if (path.empty() || !SymbolTable::getSymbolName(source) ||
          !isAutomaticLocalSymbol(source))
        return;
      auto [found, inserted] = automaticPaths.try_emplace(path, source);
      if (!inserted && found->second != source) {
        ambiguousAutomatics.insert(found->second);
        ambiguousAutomatics.insert(source);
      }
    });
  }
  // These are private capture keys, never public declaration names. Reserve
  // the namespace against all source paths, including escaped identifiers.
  std::string automaticPrefix = "$local.";
  while (llvm::any_of(reservedPaths, [&](StringRef path) {
    return path.starts_with(automaticPrefix);
  }))
    automaticPrefix.insert(automaticPrefix.size() - 1, 1, '$');
  llvm::DenseMap<Operation *, std::string> automaticKeys;

  // An automatic handle assigned only new objects stays private. A
  // method call by itself does not rebind the handle (6.6.7).
  llvm::DenseSet<Operation *> privateObjects, rebound;
  const bool hasResolver =
      !classSources.empty() &&
      llvm::any_of(design.getOps<sim::SimNetDeclOp>(), [](auto net) {
        return sim::has<sim::metadata::ResolutionFunctionSymbol>(net);
      });

  // The initializer of an automatic variable runs where the variable is
  // declared (IEEE 1800-2023 6.21), but it stays on the symbol, which may be
  // outside the source of the unit that executes the declaration.
  llvm::DenseMap<Operation *, SmallVector<Operation *>> localInitializers;
  for (const PreparedUnit &unit : analysisUnits.units) {
    if (localInitializers.contains(unit.source))
      continue;
    llvm::SetVector<Operation *> initializers;
    unit.source->walk([&](semantic::SVVariableDeclStatementOp declaration) {
      auto symbol = semanticSymbols.find(
          declaration.getReferencedSymbol().getLeafReference());
      if (symbol == semanticSymbols.end())
        return;
      if (hasResolver) {
        auto variable = dyn_cast<semantic::SVVariableSymbolOp>(symbol->second);
        if (variable &&
            variable.getLifetime() == semantic::SVVariableLifetime::Automatic) {
          auto init = getChildren(variable);
          if (init.empty() || (init.size() == 1 &&
                               isa<semantic::SVNewClassExpressionOp>(init[0])))
            privateObjects.insert(variable);
        }
      }
      if (unit.source->isAncestor(symbol->second) ||
          !isAutomaticLocalSymbol(symbol->second))
        return;
      for (Operation *initializer : getChildren(symbol->second))
        initializers.insert(initializer);
    });
    localInitializers[unit.source] = initializers.takeVector();
  }
  // The statements that a unit starts as processes of their own with fork ...
  // join_none, and the variables that these declare. The unit does not execute
  // them itself: what they read, a call of the unit does not read. It does
  // initialize the variables that the fork declares (IEEE 1800-2023 9.3.2).
  llvm::DenseSet<Operation *> forkedCode;
  llvm::DenseSet<Operation *> forkingUnits;
  for (const PreparedUnit &unit : analysisUnits.units)
    unit.source->walk([&](Operation *statement) {
      // The expression of an assign or force also has its own process
      // (4.9.2). Its captures are needed to start it, but a change to them
      // alone does not evaluate the calling expression again.
      if (unit.entryKind == sim::EntryKind::Function &&
          isa<semantic::SVProceduralAssignStatementOp>(statement)) {
        forkingUnits.insert(unit.source);
        forkedCode.insert(statement);
        return;
      }
      auto fork = dyn_cast<semantic::SVBlockStatementOp>(statement);
      if (!fork ||
          fork.getBlockKind() != semantic::SVStatementBlockKind::JoinNone)
        return;
      forkingUnits.insert(unit.source);
      SmallVector<Operation *> branches = getChildren(fork);
      if (branches.size() == 1 &&
          isa<semantic::SVStatementListOp>(branches.front()))
        branches = getChildren(branches.front());
      auto *begin = llvm::find_if_not(
          branches, llvm::IsaPred<semantic::SVVariableDeclStatementOp>);
      for (Operation *branch : llvm::make_range(begin, branches.end()))
        branch->walk([&](Operation *nested) {
          if (nested == branch)
            forkedCode.insert(nested);
          if (auto local =
                  dyn_cast<semantic::SVVariableDeclStatementOp>(nested))
            if (Operation *symbol = semanticSymbols.lookup(
                    local.getReferencedSymbol().getLeafReference()))
              forkedCode.insert(symbol);
        });
    });
  auto isForked = [&](Operation *nested, Operation *unit) {
    if (!forkingUnits.contains(unit))
      return false;
    for (; nested && nested != unit; nested = nested->getParentOp())
      if (forkedCode.contains(nested))
        return true;
    return false;
  };
  // Of the units that fork, what they read and the units they call, by whether
  // the forked code does it or the unit itself. A call that is in neither set
  // has no origin that is known, so that it counts as one of the unit.
  struct ForkedUses {
    llvm::StringSet<> forkedReads, ownReads, forkedMembers, ownMembers;
    llvm::StringSet<> forkedContainers, ownContainers;
    llvm::DenseSet<Operation *> forkedCalls, ownCalls;
    bool onlyForks(Operation *target) const {
      return forkedCalls.contains(target) && !ownCalls.contains(target);
    }
  };
  llvm::DenseMap<Operation *, ForkedUses> forkedUses;
  for (Operation *unit : forkingUnits) {
    (void)forkedUses[unit];
    result.mayNotRunInNetDelay.insert(unit);
  }
  auto recordForkedCall = [&](Operation *call, Operation *unit,
                              Operation *target) {
    if (auto uses = forkedUses.find(unit); uses != forkedUses.end())
      (isForked(call, unit) ? uses->second.forkedCalls : uses->second.ownCalls)
          .insert(target);
  };
  // Only the waiting process executes a clocking input's dynamic indices.
  // Its observer takes their values, including the results of any calls
  // (IEEE 1800-2023 14.15).
  auto executedRoot = [](const PreparedUnit &unit) {
    return unit.entryKind == sim::EntryKind::Observer
               ? getObserverReads(unit.source).root
               : unit.source;
  };
  auto walkExecutedCode = [&](const PreparedUnit &unit, auto &&visit) {
    executedRoot(unit)->walk(visit);
    for (Operation *initializer : localInitializers.lookup(unit.source))
      initializer->walk(visit);
  };

  // The object may be of a class that extends the covergroup, and then has one
  // of the derived type (IEEE 1800-2023 19.4.1).
  auto visitCovergroupFamily = [&](semantic::SVCovergroupTypeOp covergroup,
                                   auto &&visit) {
    llvm::SetVector<Operation *> family;
    family.insert(covergroup);
    for (unsigned index = 0; index < family.size(); ++index) {
      auto member = cast<semantic::SVCovergroupTypeOp>(family[index]);
      visit(member);
      for (auto derived : derivedCovergroups.lookup(member.getSemanticType()))
        family.insert(derived);
    }
  };
  auto walkConstructedCovergroups = [&](const PreparedUnit &unit,
                                        auto &&visit) {
    walkExecutedCode(
        unit, [&](semantic::SVNewCovergroupExpressionOp construct) {
          auto type = construct->getAttrOfType<TypeAttr>("semantic_type");
          auto found = type ? covergroupsByType.find(type.getValue())
                            : covergroupsByType.end();
          if (found != covergroupsByType.end())
            visit(found->second);
        });
  };
  // Visits every operation of the bins and options that a unit evaluates when
  // it constructs a covergroup (IEEE 1800-2023 19.5, 19.7).
  auto walkConstructedBins = [&](const PreparedUnit &unit, auto &&visit) {
    auto visitItems = [&](semantic::SVCovergroupTypeOp covergroup) {
      covergroup->walk<WalkOrder::PreOrder>([&](Operation *item) {
        if (!isa<semantic::SVCoverageBinSymbolOp, semantic::SVCoverageOptionOp>(
                item))
          return WalkResult::advance();
        item->walk<WalkOrder::PreOrder>(visit);
        return WalkResult::skip();
      });
    };
    walkConstructedCovergroups(unit,
                               [&](semantic::SVCovergroupTypeOp covergroup) {
                                 visitCovergroupFamily(covergroup, visitItems);
                               });
  };

  // Visits the code that a sample of a covergroup can run. The default of an
  // argument is evaluated in the call that omits it, which has a copy of it
  // (IEEE 1800-2023 13.5.3).
  auto isArgumentDefault = [](Operation *nested) {
    return bool(nested->getParentOfType<semantic::SVFormalArgumentSymbolOp>());
  };
  auto walkSampledCode = [&](semantic::SVCovergroupTypeOp covergroup,
                             auto &&visit) {
    covergroup->walk([&](Operation *nested) {
      if (!isArgumentDefault(nested))
        visit(nested);
    });
  };

  // Visits the covergroups whose expressions a unit evaluates.
  auto walkSampledCovergroups = [&](const PreparedUnit &unit, auto &&visit) {
    // Manual covergroup sampling evaluates declaration expressions in the
    // caller, so their enclosing design storage is part of the sampling ABI.
    walkExecutedCode(unit, [&](semantic::SVCallExpressionOp call) {
      if (call.getIsSystemCall() || call.getCalleeName() != "sample" ||
          !call.getReferencedSymbol())
        return;
      auto symbol =
          semanticSymbols.find(call.getReferencedSymbol()->getLeafReference());
      if (symbol == semanticSymbols.end())
        return;
      if (auto covergroup =
              symbol->second->getParentOfType<semantic::SVCovergroupTypeOp>())
        visitCovergroupFamily(covergroup, visit);
    });
    // A clock- or block-event-triggered covergroup evaluates its event and
    // sample expressions in the detached waiter or block-event sampler created
    // at each new-expression site. Seed the constructing unit with the same
    // descriptor and constant bindings so that sampler can inherit them
    // without consulting sibling IR later.
    auto effectiveCoverageEventKind = [&](semantic::SVCovergroupTypeOp group) {
      while (group && group.getCoverageEventKind() ==
                          semantic::SVCoverageEventKind::Inherited) {
        auto base = cov::get<cov::BaseGroup>(group);
        group = base ? covergroupsByType.lookup(base.getValue())
                     : semantic::SVCovergroupTypeOp{};
      }
      return group ? group.getCoverageEventKind()
                   : semantic::SVCoverageEventKind::None;
    };
    walkConstructedCovergroups(unit,
                               [&](semantic::SVCovergroupTypeOp covergroup) {
                                 auto kind =
                                     effectiveCoverageEventKind(covergroup);
                                 if (kind ==
                                         semantic::SVCoverageEventKind::Clocking ||
                                     kind ==
                                         semantic::SVCoverageEventKind::Block)
                                   visitCovergroupFamily(covergroup, visit);
                               });
  };

  // What each unit reads itself, without the constraints of the classes it
  // randomizes, which belong to the randomize() method (IEEE 1800-2023 18.6.1).
  llvm::DenseMap<Operation *, llvm::StringSet<>> procedureReads;
  // Nor are the expressions of a covergroup that a unit samples in the unit
  // itself (19.8), and what the action of an immediate assertion reads adds
  // nothing to the sensitivity of a caller either (9.2.2.2.1).
  auto addsNoSensitivity = [](Operation *reader, Operation *unit) {
    Operation *child = nullptr;
    for (Operation *parent = reader; parent && parent != unit;
         child = parent, parent = parent->getParentOp())
      if (sim::has<sim::metadata::RandomConstraintBlock>(parent) ||
          isa<semantic::SVCovergroupTypeOp>(parent) ||
          (child && isa<semantic::SVImmediateAssertionStatementOp>(parent) &&
           child != getChildren(parent).front()))
        return true;
    return false;
  };
  // Of these reads, the parts that the longest static prefix of each names, for
  // the functions that an always_comb or always_latch may call. A method of an
  // object adds nothing to its sensitivity (IEEE 1800-2023 9.2.2.2.1, 11.5.3).
  using ReadWindows = PreparedCaptures::ReadWindows;
  llvm::DenseMap<Operation *, llvm::StringMap<ReadWindows>> readWindows;
  llvm::DenseMap<Operation *, SmallVector<BitPiece>> selectedBits;
  llvm::DenseSet<Operation *> overrides;
  for (const auto &unit : analysisUnits.units)
    if (unit.entryKind == sim::EntryKind::Observer &&
        schedule::has<schedule::Field::OverrideEvaluator>(unit.source))
      overrides.insert(unit.source);
  const bool hasImplicitProcess =
      llvm::any_of(analysisUnits.units, [](const PreparedUnit &unit) {
        return unit.entryKind == sim::EntryKind::AlwaysComb ||
               unit.entryKind == sim::EntryKind::AlwaysLatch;
      });
  auto keepsReadWindows = [&](Operation *source) {
    auto subroutine = dyn_cast<semantic::SVSubroutineSymbolOp>(source);
    if (!overrides.empty() && (subroutine || overrides.contains(source)))
      return true;
    return hasImplicitProcess && subroutine &&
           (!getOwningClass(subroutine) ||
            subroutine.getIsStatic().value_or(false));
  };
  auto recordReadWindow = [&](Operation *source, Operation *reader,
                              StringRef path) {
    // Keep the capture for execution. Only live reads contribute windows
    // for implicit sensitivity (9.2.2.2.1). The step publisher supplies
    // the dependency for a sampled read, including through nested calls.
    // A const cast inside the sample still takes the current value (16.5.1).
    if (isForked(reader, source))
      return;
    ReadWindows &windows = readWindows[source][path];
    // An override observer starts at the expression itself. Include its
    // outermost select in the longest static prefix (10.6, 11.5.3).
    if (overrides.contains(source))
      source = source->getParentOp();
    for (Operation *op = reader; op && op != source; op = op->getParentOp()) {
      if (isConstCast(op))
        break;
      auto call = dyn_cast<semantic::SVCallExpressionOp>(op);
      if (call && call.getIsSystemCall() &&
          isSampledValueFunction(call.getCalleeName()))
        return;
    }
    // Follow the value up to the outermost select. Bounds and arguments
    // of a call are independent reads (9.2.2.2.1, 11.5.3).
    Operation *selection = nullptr;
    for (Operation *op = reader, *parent = op->getParentOp();
         parent && parent != source;
         op = parent, parent = parent->getParentOp()) {
      if (isa<semantic::SVConcatenationExpressionOp,
              semantic::SVReplicationExpressionOp,
              semantic::SVSimpleAssignmentPatternExpressionOp,
              semantic::SVConversionExpressionOp>(parent)) {
        // Nothing waits for an element that a constant select leaves out, also
        // if its type has no bits to map (9.2.2.2.1, 11.5.3).
        Operation *select = parent->getParentOp();
        if (isa<semantic::SVSimpleAssignmentPatternExpressionOp>(parent) &&
            isa_and_nonnull<semantic::SVMemberAccessExpressionOp,
                            semantic::SVElementSelectExpressionOp,
                            semantic::SVRangeSelectExpressionOp>(select) &&
            getChildren(select).front() == parent)
          if (auto selected = getSelectedElements(select, parent)) {
            SmallVector<Operation *> elements = getChildren(parent);
            unsigned ordinal = llvm::find(elements, op) - elements.begin();
            if (ordinal < selected->first ||
                ordinal >= selected->first + selected->second)
              return;
          }
        continue;
      }
      if (!isa<semantic::SVMemberAccessExpressionOp,
               semantic::SVElementSelectExpressionOp,
               semantic::SVRangeSelectExpressionOp>(parent) ||
          getChildren(parent).front() != op)
        break;
      selection = parent;
    }
    if (selection) {
      auto [plan, inserted] = selectedBits.try_emplace(selection);
      if (inserted)
        plan->second =
            mapExpressionBits(selection, getConstantIndex, /*storage=*/true);
      bool mapped = false;
      for (const BitPiece &piece : plan->second) {
        if (piece.operand != reader)
          continue;
        mapped = true;
        SensitivityRead read{piece.low, piece.width, piece.toBits};
        if (piece.width && !llvm::is_contained(windows, read))
          windows.push_back(read);
      }
      if (mapped)
        return;
    }
    SensitivityRead window{0, UINT64_MAX};
    if (isa<semantic::SVNamedValueExpressionOp,
            semantic::SVHierarchicalValueExpressionOp,
            semantic::SVMemberAccessExpressionOp>(reader))
      for (Operation *value = reader, *select = reader->getParentOp();
           select && select != source && !getChildren(select).empty() &&
           getChildren(select).front() == value;
           value = select, select = select->getParentOp()) {
        // A variable-size array has no fixed layout. For a constant
        // integral subscript, describe its single element by index (11.5.3).
        if (value == reader &&
            isa<semantic::SVElementSelectExpressionOp>(select)) {
          auto type = value->getAttrOfType<TypeAttr>("semantic_type");
          if (type && isa<semantic::QueueType, semantic::DynArrayType,
                          semantic::AssocArrayType>(type.getValue())) {
            if (auto index = getConstantIndex(getChildren(select)[1]);
                index && index->isSignedIntN(64))
              window = {static_cast<uint64_t>(index->getSExtValue()),
                        getContainerElementBits(select, source)};
            break;
          }
        }
        auto selected =
            getStaticSelectWindow(select, getConstantIndex, &window.toBits);
        if (!selected)
          break;
        window.offset += selected->first;
        window.width = selected->second;
      }
    if (!llvm::is_contained(windows, window))
      windows.push_back(window);
  };
  // The name of the variable, or of the part of one, that randomize() reads
  // without an expression for it. Of several names for it any will do, as they
  // share the storage. Without a width it is all of the storage.
  llvm::DenseMap<uint64_t, SmallVector<StringRef>> storagePaths;
  auto findStoragePath = [&](uint64_t id, uint64_t low,
                             std::optional<unsigned> width) {
    if (storagePaths.empty()) {
      for (const auto &descriptor : descriptors)
        if (descriptor.second.kind == DescriptorInfo::Kind::Storage)
          storagePaths[descriptor.second.id].push_back(descriptor.getKey());
      for (auto &paths : storagePaths)
        llvm::sort(paths.second);
    }
    StringRef found;
    for (StringRef path : storagePaths.lookup(id)) {
      const DescriptorInfo &storage = descriptors.find(path)->second;
      if (storage.packedViewOffset != low ||
          (width && sim::getPackedWidth(storage.type) != *width))
        continue;
      if (isContextResolvableStorage(storage))
        return path;
      if (found.empty())
        found = path;
    }
    return found;
  };
  for (const PreparedUnit &unit : analysisUnits.units) {
    // `selectsTarget` says that the value only selects the object that a write
    // changes. An event expression depends on it (9.4.2), but the implicit
    // sensitivity of always_comb does not (9.2.2.2.1).
    auto recordPathRead = [&](Operation *reader, StringRef path,
                              bool selectsTarget = false) {
      result.readDescriptors[unit.source].insert(path);
      if (auto uses = forkedUses.find(unit.source); uses != forkedUses.end())
        (isForked(reader, unit.source) ? uses->second.forkedReads
                                       : uses->second.ownReads)
            .insert(path);
      llvm::StringSet<> &reads = procedureReads[unit.source];
      if (selectsTarget || reads.contains(path) ||
          addsNoSensitivity(reader, unit.source))
        return;
      reads.insert(path);
    };
    const bool keepsWindows = keepsReadWindows(unit.source);
    auto recordRead = [&](Operation *reader, StringRef path) {
      // An explicit sampling clock is captured for its sampler. It is not
      // an operand of the enclosing value observer (16.9.3, 10.6.2).
      if (unit.entryKind == sim::EntryKind::Observer)
        if (auto clock =
                reader
                    ->getParentOfType<semantic::SVClockingEventExpressionOp>();
            clock && unit.source->isAncestor(clock))
          return;
      recordPathRead(reader, path);
      if (keepsWindows && !addsNoSensitivity(reader, unit.source))
        recordReadWindow(unit.source, reader, path);
    };
    llvm::StringSet<> seenPaths;
    llvm::StringSet<> seenLocals;
    llvm::StringSet<> localPatternVars;
    llvm::StringSet<> seenConstants;
    bool clockingEventMonitor =
        isa<semantic::SVClockingBlockSymbolOp>(unit.source) &&
        (unit.source->hasAttr(clockingEventMonitorRequiredAttrName) ||
         unit.source->hasAttr(clockingEventListAttrName));
    if (clockingEventMonitor) {
      StringRef path = getHierarchyName(unit.source);
      auto descriptor = descriptors.find(path);
      if (path.empty() || descriptor == descriptors.end() ||
          descriptor->second.kind != DescriptorInfo::Kind::Event) {
        emitError(getSemanticLocation(unit.source))
            << "clocking event monitor has no event descriptor";
        invalid = true;
      } else {
        seenPaths.insert(path);
        result.descriptors[unit.source].push_back(
            {path.str(), descriptor->second});
      }
    }
    // IEEE 1800-2023 13.4.2: the return variable of a static function is
    // static, and the function returns its value even where the body does
    // not name it. That is the variable's initial value until some call
    // assigns it, which a default made at the return equals unless it makes
    // a new event (6.17). Then every call returns the variable's one event.
    if (auto subroutine = dyn_cast<semantic::SVSubroutineSymbolOp>(unit.source))
      if (std::optional<StringRef> path = subroutine.getReturnVariablePath()) {
        auto descriptor = descriptors.find(*path);
        if (descriptor != descriptors.end() &&
            descriptor->second.kind == DescriptorInfo::Kind::Storage &&
            holdsEvent(descriptor->second.type) &&
            seenPaths.insert(*path).second) {
          result.descriptors[unit.source].push_back(
              {path->str(), descriptor->second});
          recordRead(unit.source, *path);
        }
      }
    if (unit.entryKind == sim::EntryKind::Observer) {
      semantic::SVSubroutineSymbolOp subroutine =
          getOwningSubroutine(unit.source);
      semantic::SVCovergroupTypeOp covergroup =
          unit.source->getParentOfType<semantic::SVCovergroupTypeOp>();
      semantic::SVClassTypeOp owner =
          subroutine   ? getOwningClass(subroutine)
          : covergroup ? covergroup->getParentOfType<semantic::SVClassTypeOp>()
                       : semantic::SVClassTypeOp{};
      const bool needsThis =
          owner && !isClockingBlockExpression(unit.source) &&
          ((subroutine && !subroutine.getIsStatic().value_or(false)) ||
           (!subroutine && covergroup));
      if (needsThis) {
        FailureOr<Type> type = getNormalizedSemanticType(owner);
        std::optional<StringRef> path = subroutine
                                            ? subroutine.getThisVariablePath()
                                            : owner.getThisVariablePath();
        if (failed(type) || !path) {
          emitError(getSemanticLocation(unit.source))
              << "observer in an instance class context has no resolved this "
                 "binding";
          invalid = true;
        } else {
          result.observerValues[unit.source].push_back(
              {path->str(), *type, false, false});
        }
      }
      auto reads = getObserverReads(unit.source);
      for (auto [ordinal, index] : llvm::enumerate(reads.indices)) {
        FailureOr<Type> type = getNormalizedSemanticType(index);
        if (failed(type))
          return failure();
        // A waiting process can supply a two-state word directly or a
        // private cell for wider or four-state values. Covergroup events
        // outlive registration and require a persistent handle (19.3).
        auto word = dyn_cast<IntegerType>(*type);
        Type capture = *type;
        if (covergroup)
          capture = sim::DynamicArrayType::get(index->getContext(), *type);
        else if (!word || word.getWidth() > 64)
          capture = sim::RefType::get(index->getContext(), *type);
        result.observerValues[unit.source].push_back(
            {getClockingIndexPath(ordinal), capture});
      }
      if (unit.observerResult == ObserverResult::Differs) {
        FailureOr<Type> type = getNormalizedSemanticType(unit.source);
        if (auto coerced =
                sim::get<sim::metadata::ObserverCoercedType>(unit.source))
          type = coerced.getValue();
        if (failed(type))
          invalid = true;
        else
          result.observerValues[unit.source].push_back(
              {displayedValuePath.str(), getDisplayedValueType(*type)});
      }
      if (unit.observerResult == ObserverResult::Flips) {
        FailureOr<Type> type = getNormalizedSemanticType(unit.source);
        MLIRContext *context = unit.source->getContext();
        if (failed(type)) {
          invalid = true;
        } else {
          result.observerValues[unit.source].push_back(
              {latestValuePath.str(), sim::RefType::get(context, *type)});
          result.observerValues[unit.source].push_back(
              {flippedBitPath.str(),
               sim::RefType::get(context, IntegerType::get(context, 1))});
        }
      }
    }
    auto qualifiedAutomaticPath =
        [&](StringRef path, SymbolRefAttr reference,
            Operation *referencedSymbol) -> std::optional<std::string> {
      if (!reference || !referencedSymbol ||
          !isAutomaticLocalSymbol(referencedSymbol) ||
          (!descriptors.contains(path) &&
           !isa<semantic::SVPatternVarSymbolOp>(referencedSymbol) &&
           !ambiguousAutomatics.contains(referencedSymbol)))
        return std::nullopt;
      auto found = automaticKeys.find(referencedSymbol);
      if (found != automaticKeys.end())
        return found->second;
      SmallVector<StringAttr> names;
      auto module = referencedSymbol->getParentOfType<ModuleOp>();
      for (Operation *symbol = referencedSymbol; symbol && symbol != module;
           symbol = symbol->getParentOp())
        if (auto name = SymbolTable::getSymbolName(symbol))
          names.push_back(name);
      if (names.empty())
        return std::nullopt;
      SmallVector<FlatSymbolRefAttr> nested;
      for (StringAttr name :
           llvm::reverse(ArrayRef<StringAttr>(names).drop_back()))
        nested.push_back(FlatSymbolRefAttr::get(name));
      auto canonical = SymbolRefAttr::get(names.back(), nested);
      if (!module ||
          sourceSymbols.lookupSymbolIn(module, canonical) != referencedSymbol) {
        emitError(getSemanticLocation(referencedSymbol))
            << "automatic capture has no exact source symbol identity";
        invalid = true;
        return std::nullopt;
      }
      std::string key = automaticPrefix;
      llvm::raw_string_ostream stream(key);
      canonical.print(stream);
      stream.flush();
      return automaticKeys.try_emplace(referencedSymbol, std::move(key))
          .first->second;
    };
    std::function<void(Operation *)> collectBinding = [&](Operation *nested) {
      if (isa<semantic::SVEventTriggerStatementOp>(nested)) {
        recordPublication(unit.source);
        result.mayNotRunInNetDelay.insert(unit.source);
      } else if (isa<semantic::SVProceduralAssignStatementOp,
                     semantic::SVProceduralDeassignStatementOp,
                     semantic::SVDisableStatementOp,
                     semantic::SVDisableForkStatementOp>(nested)) {
        result.mayNotRunInNetDelay.insert(unit.source);
      }
      if (auto path = sim::get<sim::metadata::InterconnectLeafPath>(nested)) {
        auto descriptor = descriptors.find(path.getValue());
        if (descriptor == descriptors.end() ||
            descriptor->second.kind != DescriptorInfo::Kind::Net) {
          emitError(getSemanticLocation(nested))
              << "interconnect leaf has no typed net descriptor: "
              << path.getValue();
          invalid = true;
          return;
        }
        if (seenPaths.insert(path.getValue()).second)
          result.descriptors[unit.source].push_back(
              {path.getValue().str(), descriptor->second});
        if (isWrittenReferenceUse(nested))
          writtenDescriptors[unit.source].insert(path.getValue());
        if (!isWriteOnly(nested))
          recordRead(nested, path.getValue());
        return;
      }
      if (isa<semantic::SVCycleDelayControlOp>(nested)) {
        auto path =
            nested->getAttrOfType<StringAttr>(clockingEventPathAttrName);
        if (!path)
          return;
        auto descriptor = descriptors.find(path.getValue());
        if (descriptor == descriptors.end())
          return;
        if (seenPaths.insert(path.getValue()).second)
          result.descriptors[unit.source].push_back(
              {path.getValue().str(), descriptor->second});
        recordRead(nested, path.getValue());
        if (Operation *formal = staticFormals.lookup(path.getValue()))
          formalUses.push_back(
              {formal, nested, unit.source, /*observed=*/true});
        return;
      }
      if (nested->hasAttr(clockingVariableAttrName)) {
        auto paths = getClockingVariablePaths(nested);
        auto captureDescriptor = [&](StringAttr path, bool read, bool written,
                                     bool source = false) {
          if (!path)
            return;
          auto descriptor = descriptors.find(path.getValue());
          if (descriptor == descriptors.end())
            return;
          if (seenPaths.insert(path.getValue()).second)
            result.descriptors[unit.source].push_back(
                {path.getValue().str(), descriptor->second});
          if (read)
            recordRead(nested, path.getValue());
          if (written)
            writtenDescriptors[unit.source].insert(path.getValue());
          // The sampler of the clocking block reads its clock and the source
          // of an input, whichever unit names the clocking variable.
          if (Operation *formal = staticFormals.lookup(path.getValue()))
            formalUses.push_back(
                {formal, nested, unit.source, !isWriteOnly(nested) || !source});
        };
        bool written = isWrittenReferenceUse(nested);
        // A published clocking input changes only when its sampler writes
        // the private sample storage. Every reader captures that storage so
        // all read sites share one sampler; an observer or function depends
        // on it instead of the raw source and clock the sampler watches.
        auto publication = descriptors.find(paths.sample);
        bool published = publication != descriptors.end() &&
                         !isWriteOnly(nested);
        bool publicationDependency =
            published && (unit.entryKind == sim::EntryKind::Observer ||
                          unit.entryKind == sim::EntryKind::Function);
        if (published) {
          if (seenPaths.insert(publication->getKey()).second)
            result.descriptors[unit.source].push_back(
                {publication->getKey().str(), publication->second});
          if (publicationDependency)
            recordRead(nested, publication->getKey());
        }
        captureDescriptor(paths.source,
                          !publicationDependency && !isWriteOnly(nested),
                          written, /*source=*/true);
        captureDescriptor(paths.event, !publicationDependency,
                          /*written=*/false);
        captureDescriptor(paths.rawEvent, !publicationDependency,
                          /*written=*/false);
        if (written && !paths.source) {
          auto reference =
              nested->getAttrOfType<SymbolRefAttr>("referenced_symbol");
          auto symbol = reference
                            ? semanticSymbols.find(reference.getLeafReference())
                            : semanticSymbols.end();
          if (symbol != semanticSymbols.end() &&
              isa<semantic::SVClockVarSymbolOp>(symbol->second))
            for (Operation *expression : getChildren(symbol->second))
              expression->walk<WalkOrder::PreOrder>(
                  [&](Operation *child) { collectBinding(child); });
        }
        return;
      }
      auto binding = getBindingReference(nested);
      if (!binding) {
        if (auto member =
                dyn_cast<semantic::SVMemberAccessExpressionOp>(nested)) {
          // Any instance of the interface may be the one that it names (25.9).
          if (!interfaceFormals.empty())
            if (auto key = getVirtualInterfaceMemberKey(member))
              for (Operation *formal : interfaceFormals.lookup(*key))
                formalUses.push_back({formal, nested, unit.source,
                                      !isWriteOnly(nested) ||
                                          isProceduralContinuousUse(nested) ||
                                          selectsThroughHandle(nested)});
          if (isWrittenReferenceUse(nested)) {
            auto name = member->getAttrOfType<StringAttr>("member_name");
            recordPublication(unit.source,
                              name ? name.getValue() : StringRef{});
            if (isNonblockingWriteUse(nested))
              result.mayNotRunInNetDelay.insert(unit.source);
          }
        }
        return;
      }
      StringRef path = binding->path;
      SymbolRefAttr reference = binding->symbol;
      if (!isa<semantic::SVVariableDeclStatementOp>(nested) &&
          isFixedForeachCollectionUse(nested))
        return;
      Operation *referencedSymbol =
          reference ? sourceSymbols.lookupSymbolIn(
                          unit.source->getParentOfType<ModuleOp>(), reference)
                    : nullptr;
      if (hasResolver && referencedSymbol &&
          isa<semantic::SVNamedValueExpressionOp>(nested) &&
          !selectsThroughHandle(nested) && isWrittenReferenceUse(nested)) {
        auto assignment =
            dyn_cast<semantic::SVAssignmentExpressionOp>(nested->getParentOp());
        if (!assignment || !privateObjects.contains(referencedSymbol) ||
            !isa<semantic::SVNewClassExpressionOp>(
                getChildren(assignment).back()))
          rebound.insert(referencedSymbol);
      }
      // Function formals are already represented by public argument bindings.
      // Static tasks retain their descriptor capture because overlapping
      // activations copy each formal into shared task storage. Production
      // formals are different: 18.17 places them in the randsequence's
      // automatic scope, so they require activation-local bindings.
      auto functionFormal =
          dyn_cast_or_null<semantic::SVFormalArgumentSymbolOp>(
              referencedSymbol);
      if (!functionFormal)
        functionFormal = getMergedFormalVariable(referencedSymbol);
      // An argument of a static subroutine is a variable of the design for the
      // code outside of the subroutine. A process that the subroutine forks and
      // a $strobe or $monitor of it can read it after a later call.
      bool staticFormal = functionFormal && isStaticFormal(functionFormal);
      bool foreignFormal =
          staticFormal &&
          !getOwningSubroutine(functionFormal)->isAncestor(nested);
      if (foreignFormal || (staticFormal && (isForked(nested, unit.source) ||
                                             isPostponedDisplayUse(nested))))
        formalUses.push_back({functionFormal, nested, unit.source,
                              !foreignFormal || !isWriteOnly(nested) ||
                                  isProceduralContinuousUse(nested) ||
                                  selectsThroughHandle(nested),
                              !foreignFormal});
      if (unit.entryKind == sim::EntryKind::Function && functionFormal &&
          !foreignFormal && !isRandSequenceFormal(referencedSymbol)) {
        // Automatic value arguments are private copies. The assignments
        // that copy output and inout values back are writes in the caller
        // (13.5.1). A ref write depends on the actual at each call (13.5.2).
        if (isWrittenReferenceUse(nested)) {
          if (staticFormal || selectsThroughHandle(nested))
            recordPublication(unit.source, staticFormal
                                               ? getDebugName(functionFormal)
                                               : StringRef{});
          else if (functionFormal.getDirection() ==
                   semantic::SVArgumentDirection::Ref)
            writtenRefs.insert(functionFormal);
        }
        if (isWrittenReferenceUse(nested) && isNonblockingWriteUse(nested))
          result.mayNotRunInNetDelay.insert(unit.source);
        return;
      }
      // Freeze the exact automatic identity before cloning. Source declaration
      // names remain unchanged; only private executable lookup uses this key.
      bool automaticLocal =
          referencedSymbol && isAutomaticLocalSymbol(referencedSymbol);
      // Defer whole assignments to the function's own result until all
      // paths and outside references are known (13.4.1).
      bool assignsResult = false;
      if (referencedSymbol && isStaticReturnVariable(referencedSymbol)) {
        auto owner = getOwningSubroutine(referencedSymbol);
        auto assignment =
            dyn_cast<semantic::SVAssignmentExpressionOp>(nested->getParentOp());
        if (owner != unit.source)
          observedResults.insert(referencedSymbol);
        else if (assignment && isWriteOnly(nested) &&
                 !assignment.getHasTimingControl() &&
                 assignment.getAssignmentKind() ==
                     semantic::SVAssignmentKind::Blocking) {
          resultAssignments[owner].push_back(assignment);
          assignsResult = true;
        } else if (!isWriteOnly(nested)) {
          result.savedReturnReaders.insert(owner);
          // Returning the saved value unchanged does not publish a new value.
          if (!isa<semantic::SVReturnStatementOp>(nested->getParentOp()))
            observedResults.insert(referencedSymbol);
        }
      }
      if (!assignsResult && !isa<semantic::SVVariableDeclStatementOp>(nested) &&
          isWrittenReferenceUse(nested) &&
          (selectsThroughHandle(nested) ||
           (!automaticLocal &&
            !(unit.entryKind == sim::EntryKind::Function &&
              isPrivateFunctionVariable(referencedSymbol, unit.source)))))
        recordPublication(unit.source,
                          referencedSymbol && !selectsThroughHandle(nested)
                              ? getDebugName(referencedSymbol)
                              : StringRef{});
      if (!isa<semantic::SVVariableDeclStatementOp>(nested) &&
          isWrittenReferenceUse(nested) && isNonblockingWriteUse(nested))
        result.mayNotRunInNetDelay.insert(unit.source);
      std::string localPath;
      if (auto qualified =
              qualifiedAutomaticPath(path, reference, referencedSymbol)) {
        localPath = std::move(*qualified);
        path = localPath;
        nested->setAttr("referenced_path",
                        StringAttr::get(nested->getContext(), path));
      }
      auto descriptor = descriptors.find(path);
      if (descriptor != descriptors.end() && !automaticLocal) {
        if (seenPaths.insert(path).second)
          result.descriptors[unit.source].push_back(
              {path.str(), descriptor->second});
        if (referencedSymbol &&
            isa<semantic::SVSubroutineSymbolOp>(unit.source) &&
            referencedSymbol != unit.source &&
            containsNestedOperation(unit.source, referencedSymbol))
          subroutineLocalDescriptors[unit.source].insert(path);
        if (isWrittenReferenceUse(nested)) {
          writtenDescriptors[unit.source].insert(path);
          WriteExtent extent = getWriteExtent(nested);
          if (extent == WriteExtent::Part)
            result.partWrittenDescriptors[unit.source].insert(path);
          else if (extent == WriteExtent::Whole)
            result.wholeWrittenDescriptors[unit.source].insert(path);
          if (isNonblockingWriteUse(nested))
            result.nonblockingWrittenDescriptors[unit.source].insert(path);
        }
        if (!isa<semantic::SVVariableDeclStatementOp>(nested) &&
            !isWriteOnly(nested)) {
          if (keepsWindows && namesClassReceiver(nested))
            recordPathRead(nested, path, /*selectsTarget=*/true);
          else
            recordRead(nested, path);
          if (isContainerReadUse(nested)) {
            result.containerReadDescriptors[unit.source].insert(path);
            if (auto uses = forkedUses.find(unit.source);
                uses != forkedUses.end())
              (isForked(nested, unit.source) ? uses->second.forkedContainers
                                             : uses->second.ownContainers)
                  .insert(path);
          }
        } else if (selectsThroughHandle(nested)) {
          recordPathRead(nested, path, /*selectsTarget=*/true);
        }
        return;
      }
      if (!referencedSymbol)
        return;
      // A foreach iterator normally remains an SSA value. An observer is
      // invoked after its enclosing process suspends, so its capture ABI needs
      // the stable automatic cell that owns the iterator during this loop.
      if (unit.entryKind == sim::EntryKind::Observer &&
          isa<semantic::SVIteratorSymbolOp>(referencedSymbol)) {
        // An array method's `with` clause in the observed expression binds
        // its own iterator (IEEE 1800-2023 7.12).
        auto reference =
            nested->getAttrOfType<SymbolRefAttr>("referenced_symbol");
        for (Operation *ancestor = nested->getParentOp(); reference && ancestor;
             ancestor = ancestor->getParentOp()) {
          if (auto call = dyn_cast<semantic::SVCallExpressionOp>(ancestor);
              call && call.getIteratorVariableSymbolAttr() == reference)
            return;
          if (ancestor == unit.source)
            break;
        }
        FailureOr<Type> type = getNormalizedSemanticType(referencedSymbol);
        if (failed(type)) {
          invalid = true;
          return;
        }
        if (seenLocals.insert(path).second) {
          result.observerLocals[unit.source].push_back(
              {path.str(), *type, true, false});
          if (!markForeachIteratorObserverCapture(nested, referencedSymbol,
                                                  sourceSymbols)) {
            emitError(getSemanticLocation(nested))
                << "observer foreach iterator has no owning loop dimension";
            invalid = true;
          }
        }
        return;
      }
      if (isa<semantic::SVParameterSymbolOp, semantic::SVEnumValueSymbolOp,
              semantic::SVSpecparamSymbolOp>(referencedSymbol)) {
        if (auto type = nested->getAttrOfType<TypeAttr>("semantic_type");
            type && isa<ir::UnboundedType>(type.getValue()))
          return;
        if (!seenConstants.insert(path).second)
          return;
        FailureOr<sim::FrozenConstantAttr> value =
            freezeSemanticConstant(referencedSymbol);
        if (failed(value)) {
          invalid = true;
          return;
        }
        result.constants[unit.source].push_back({path.str(), *value});
        return;
      }
      bool observerNet = unit.entryKind == sim::EntryKind::Observer &&
                         isa<semantic::SVNetSymbolOp>(referencedSymbol);
      if (!isa<semantic::SVVariableSymbolOp, semantic::SVPatternVarSymbolOp>(
              referencedSymbol) &&
          !observerNet && !isRandSequenceFormal(referencedSymbol) &&
          !(unit.entryKind == sim::EntryKind::Observer &&
            isa<semantic::SVFormalArgumentSymbolOp>(referencedSymbol)))
        return;
      // An observer in an instance method already binds `this`, the handle
      // of the object the method was invoked on (IEEE 1800-2023 8.11), as a
      // value; naming it reads that binding, not storage to watch.
      if (unit.entryKind == sim::EntryKind::Observer)
        if (auto values = result.observerValues.find(unit.source);
            values != result.observerValues.end() &&
            llvm::any_of(values->second, [&](const PreparedLocal &value) {
              return value.path == path;
            }))
          return;
      // A constraint function expanded into this unit names the object that
      // randomize() was called on, which is no variable of the unit.
      auto variable = dyn_cast<semantic::SVVariableSymbolOp>(referencedSymbol);
      if (variable && variable.getIsCompilerGenerated().value_or(false) &&
          variable.getName().value_or("") == "this" &&
          unit.entryKind != sim::EntryKind::Observer &&
          !unit.source->isAncestor(referencedSymbol))
        return;
      FailureOr<Type> type = getNormalizedSemanticType(referencedSymbol);
      if (failed(type)) {
        invalid = true;
        return;
      }
      bool observerLocalPattern =
          unit.entryKind == sim::EntryKind::Observer &&
          isa<semantic::SVVariablePatternOp>(nested);
      if (observerLocalPattern)
        localPatternVars.insert(path);
      if (seenLocals.insert(path).second) {
        // A pattern variable bound inside an observer expression belongs to
        // that observer's own evaluation (IEEE 1800-2023 12.6.3), not to the
        // enclosing activation's capture ABI.
        auto &destination =
            unit.entryKind == sim::EntryKind::Observer && !observerLocalPattern
                ? result.observerLocals[unit.source]
                : result.locals[unit.source];
        auto formal =
            dyn_cast<semantic::SVFormalArgumentSymbolOp>(referencedSymbol);
        bool covergroupRef =
            formal &&
            formal.getDirection() == semantic::SVArgumentDirection::Ref &&
            !formal.getIsCoverageSampleFormal().value_or(false) &&
            formal->getParentOfType<semantic::SVCovergroupTypeOp>();
        destination.push_back(
            {path.str(), *type, isAutomaticLocalSymbol(referencedSymbol),
             isa<semantic::SVPatternVarSymbolOp>(referencedSymbol), observerNet,
             covergroupRef, referencedSymbol});
        // An observer reads the local; it never runs its initializer.
        if (unit.entryKind != sim::EntryKind::Observer)
          referencedSymbol->walk<WalkOrder::PreOrder>(
              [&](Operation *initializerNode) {
                collectBinding(initializerNode);
              });
      }
      if (unit.entryKind == sim::EntryKind::Observer &&
          !localPatternVars.contains(path) &&
          (!isWriteOnly(nested) || selectsThroughHandle(nested)))
        result.observerReadLocals[unit.source].insert(path);
    };

    // Runtime foreach lowering binds each iterator by the frozen path stored
    // in loop_dimensions. Keep that metadata in lockstep with body uses when
    // an iterator shadows storage carrying the same source hierarchy.
    auto qualifyIterators = [&](auto foreach) {
      SmallVector<Attribute> dimensions;
      dimensions.reserve(foreach.getLoopDimensions().size());
      bool changed = false;
      for (Attribute attribute : foreach.getLoopDimensions()) {
        auto dimension = dyn_cast<DictionaryAttr>(attribute);
        auto path =
            dimension
                ? dimension.getAs<StringAttr>(foreach_metadata::iteratorPath)
                : StringAttr{};
        auto reference = dimension ? dimension.getAs<SymbolRefAttr>(
                                         foreach_metadata::iteratorSymbol)
                                   : SymbolRefAttr{};
        Operation *referencedSymbol =
            reference ? sourceSymbols.lookupSymbolIn(
                            unit.source->getParentOfType<ModuleOp>(), reference)
                      : nullptr;
        auto qualified =
            path ? qualifiedAutomaticPath(path.getValue(), reference,
                                          referencedSymbol)
                 : std::nullopt;
        if (!qualified) {
          dimensions.push_back(attribute);
          continue;
        }
        NamedAttrList rewritten(dimension);
        rewritten.set(foreach_metadata::iteratorPath,
                      StringAttr::get(foreach.getContext(), *qualified));
        dimensions.push_back(
            DictionaryAttr::get(foreach.getContext(), rewritten.getAttrs()));
        changed = true;
      }
      if (changed)
        foreach
          ->setAttr("loop_dimensions",
                    ArrayAttr::get(foreach.getContext(), dimensions));
    };
    unit.source->walk([&](Operation *nested) {
      llvm::TypeSwitch<Operation *>(nested)
          .Case<semantic::SVForeachLoopStatementOp,
                semantic::SVForeachConstraintOp>(qualifyIterators);
    });

    walkExecutedCode(unit, [&](semantic::SVCallExpressionOp call) {
      auto reference = call.getIteratorVariableSymbolAttr();
      auto path = call.getIteratorVariablePathAttr();
      if (!reference || !path)
        return;
      auto *source = sourceSymbols.lookupSymbolIn(
          unit.source->getParentOfType<ModuleOp>(), reference);
      if (auto qualified =
              qualifiedAutomaticPath(path.getValue(), reference, source))
        call.setIteratorVariablePathAttr(
            StringAttr::get(call.getContext(), *qualified));
    });

    bool initializesDesignStorage =
        isa<semantic::SVVariableSymbolOp>(unit.source);
    if (auto property =
            dyn_cast<semantic::SVClassPropertySymbolOp>(unit.source))
      initializesDesignStorage =
          property.getLifetime() == semantic::SVVariableLifetime::Static;
    if (initializesDesignStorage) {
      StringRef path = getHierarchyName(unit.source);
      auto descriptor = descriptors.find(path);
      if (descriptor == descriptors.end()) {
        emitError(getSemanticLocation(unit.source))
            << "design initializer has no storage descriptor";
        invalid = true;
      } else if (seenPaths.insert(path).second) {
        result.descriptors[unit.source].push_back(
            {path.str(), descriptor->second});
      }
    }
    if (clockingEventMonitor) {
      for (Operation *child : getChildren(unit.source)) {
        if (isa<semantic::SVClockVarSymbolOp>(child))
          continue;
        child->walk<WalkOrder::PreOrder>([&](Operation *nested) {
          if (isConstantSizeQueryCall(nested))
            return WalkResult::skip();
          collectBinding(nested);
          return WalkResult::advance();
        });
      }
    } else {
      // Only the captured subtrees are supplied by the arming unit. The
      // observer still needs constants in other dimensions and widths.
      // Fixed-size $bits and constant-folded array queries do not evaluate
      // their operands (IEEE 1800-2023 20.6.2, 20.7).
      unit.source->walk<WalkOrder::PreOrder>([&](Operation *nested) {
        if (unit.entryKind == sim::EntryKind::Observer &&
            sim::has<sim::metadata::ClockingIndex>(nested))
          return WalkResult::skip();
        if (isConstantSizeQueryCall(nested)) {
          // Even unevaluated arguments contribute their names to @*
          // (9.4.2.2). Only collect the names, never execute the query.
          for (Operation *parent = nested->getParentOp(); parent;
               parent = parent->getParentOp()) {
            if (isa<semantic::SVTimedStatementOp>(parent) &&
                isa<semantic::SVImplicitEventControlOp>(
                    getChildren(parent).front())) {
              nested->walk([&](Operation *arg) {
                if (isa<semantic::SVNamedValueExpressionOp,
                        semantic::SVHierarchicalValueExpressionOp>(arg))
                  collectBinding(arg);
              });
              break;
            }
            if (parent == unit.source)
              break;
          }
          return WalkResult::skip();
        }
        collectBinding(nested);
        return WalkResult::advance();
      });
    }

    // Explicit randomize property names are compile-time selectors and are
    // erased before this analysis. Static selections still need their
    // class-wide value and compiler-owned randc state references in the unit
    // ABI. Freeze those descriptor captures from the prepared property plan;
    // they are writes, while any genuine constraint read is discovered from
    // the cloned constraint expressions above.
    walkExecutedCode(unit, [&](semantic::SVCallExpressionOp call) {
      auto properties = sim::get<sim::metadata::RandomProperties>(call);
      if (!properties)
        return;
      bool scopeRandomize = sim::has<sim::metadata::RandomizeScope>(call);
      SmallVector<Attribute> rewrittenProperties;
      rewrittenProperties.reserve(properties.size());
      bool rewroteProperties = false;
      for (auto property : properties.getAsRange<sim::RandomPropertyAttr>()) {
        if (scopeRandomize) {
          StringAttr path = property.getPath();
          SymbolRefAttr reference = property.getSymbol();
          Operation *referencedSymbol = nullptr;
          if (reference)
            referencedSymbol = sourceSymbols.lookupSymbolIn(
                unit.source->getParentOfType<ModuleOp>(), reference);
          auto qualified =
              path ? qualifiedAutomaticPath(path.getValue(), reference,
                                            referencedSymbol)
                   : std::nullopt;
          if (qualified) {
            property = property.withPath(
                StringAttr::get(call.getContext(), *qualified));
            rewroteProperties = true;
          }
        }
        rewrittenProperties.push_back(property);
        SmallVector<StringAttr, 4> paths{property.getPath()};
        if (sim::RandomCycleStateAttr cycle = property.getCycle();
            cycle && !cycle.isInstanceState())
          for (Attribute state :
               {cycle.getKey(), cycle.getPosition(), cycle.getDomain()})
            paths.push_back(cast<StringAttr>(state));
        for (StringAttr path : paths) {
          if (!path)
            continue;
          auto descriptor = descriptors.find(path.getValue());
          if (descriptor == descriptors.end() ||
              descriptor->second.kind != DescriptorInfo::Kind::Storage) {
            // Scope-randomized automatic locals and formal arguments are
            // already present in the unit-local binding inventory. Only
            // design/static scope variables have descriptor-backed state.
            if (scopeRandomize)
              continue;
            emitError(getSemanticLocation(call))
                << "static randomization state has no storage descriptor: "
                << path.getValue();
            invalid = true;
            continue;
          }
          if (seenPaths.insert(path.getValue()).second)
            result.descriptors[unit.source].push_back(
                {path.getValue().str(), descriptor->second});
          writtenDescriptors[unit.source].insert(path.getValue());
        }
      }
      if (rewroteProperties)
        sim::set<sim::metadata::RandomProperties>(
            call, ArrayAttr::get(call.getContext(), rewrittenProperties));
    });

    // A call that takes the constraints of its class from the template of the
    // class has no copy of them. They are read all the same whenever the unit
    // runs, so a wait or an event control that evaluates it depends on them
    // (IEEE 1800-2023 9.4.2, 9.4.3), but not as reads of the unit itself
    // (9.2.2.2.1).
    walkExecutedCode(unit, [&](semantic::SVCallExpressionOp call) {
      auto symbol = sim::get<sim::metadata::RandomizeConstraintTemplate>(call);
      if (!symbol)
        return;
      auto constraints =
          sourceSymbols.lookupSymbolIn<sim::SimRandomConstraintTemplateOp>(
              design, symbol);
      if (!constraints) {
        emitError(getSemanticLocation(call))
            << "randomize constraint template does not resolve: " << symbol;
        invalid = true;
        return;
      }
      ArrayAttr references = constraints.getReferencesAttr();
      if (!references)
        return;
      for (auto reference :
           references.getAsRange<sim::RandomValueReferenceAttr>()) {
        if (reference.getKind() != sim::RandomValueReferenceKind::Storage)
          continue;
        StringRef path =
            findStoragePath(reference.getStorage().getValue().getZExtValue(),
                            reference.getLow(), reference.getWidth());
        if (path.empty()) {
          emitError(getSemanticLocation(call))
              << "randomize constraint reads a variable without a storage "
                 "descriptor";
          invalid = true;
          continue;
        }
        result.readDescriptors[unit.source].insert(path);
        if (Operation *formal = staticFormals.lookup(path))
          formalUses.push_back({formal, call, unit.source, /*observed=*/true});
      }
    });

    // So are the modes that all objects of a class share, by randomize() and by
    // the method that returns one of them (18.8, 18.9).
    walkExecutedCode(unit, [&](semantic::SVCallExpressionOp call) {
      auto recordMode = [&](uint64_t storage) {
        StringRef path = findStoragePath(storage, /*low=*/0, std::nullopt);
        if (!path.empty())
          result.readDescriptors[unit.source].insert(path);
      };
      bool isRandomize = sim::has<sim::metadata::Randomize>(call);
      if (!isRandomize && getChildren(call).size() != 1)
        return;
      if (auto storages =
              sim::get<sim::metadata::ConstraintModeStaticStorages>(call))
        for (int64_t storage : storages.asArrayRef())
          if (storage >= 0)
            recordMode(storage);
      if (auto properties = sim::get<sim::metadata::RandomProperties>(call))
        for (auto property : properties.getAsRange<sim::RandomPropertyAttr>())
          for (std::optional<uint64_t> storage :
               {property.getModeStorage(), property.getElementModeStorage()})
            if (storage)
              recordMode(*storage);
      for (IntegerAttr storage :
           {sim::get<sim::metadata::ConstraintModeStaticStorage>(call),
            sim::get<sim::metadata::RandModeStaticStorage>(call),
            sim::get<sim::metadata::RandModeArrayStorage>(call)})
        if (storage)
          recordMode(storage.getValue().getZExtValue());
    });

    walkSampledCovergroups(unit, [&](semantic::SVCovergroupTypeOp covergroup) {
      covergroup->walk<WalkOrder::PreOrder>([&](Operation *nested) {
        if (!isArgumentDefault(nested))
          collectBinding(nested);
      });
    });
    walkConstructedBins(unit,
                        [&](Operation *nested) { collectBinding(nested); });
    if (auto connection = dyn_cast<semantic::SVPortConnectionOp>(unit.source)) {
      StringRef internal = connection.getInternalPath().value_or(StringRef{});
      if (!internal.empty())
        if (auto descriptor = descriptors.find(internal);
            descriptor != descriptors.end() &&
            seenPaths.insert(internal).second)
          result.descriptors[unit.source].push_back(
              {internal.str(), descriptor->second});
    }
  }
  if (invalid)
    return failure();

  // Both forms of return assign the same implicit variable (13.4.1).
  // A private result assigned on every path cannot publish shared state.
  for (const PreparedUnit &unit : analysisUnits.units) {
    auto function = dyn_cast<semantic::SVSubroutineSymbolOp>(unit.source);
    if (!function || function.getIsDpiImport().value_or(false))
      continue;
    auto children = getChildren(function);
    auto found = llvm::find_if(children, isStaticReturnVariable);
    if (found == children.end())
      continue;
    Operation *variable = *found;
    StringRef path = getHierarchyName(variable);
    auto &captures = result.descriptors[function];
    bool named = llvm::any_of(
        captures, [&](const auto &capture) { return capture.first == path; });
    bool visible = observedResults.contains(variable) ||
                   dumpCoverage.covers(variable) || (named && vpiCanObserve);
    auto writes = getReturnedValues(function);
    bool returns = !writes.empty();
    if (returns)
      result.returnsValue.insert(function);
    if (auto assignments = resultAssignments.find(function);
        assignments != resultAssignments.end())
      llvm::append_range(writes, assignments->second);
    bool retained = !writes.empty() && returnsEarlierValue(function, writes);
    if (retained)
      result.savedReturnReaders.insert(function);
    if (!named) {
      if (!visible && !retained)
        continue;
      auto descriptor = descriptors.find(path);
      if (descriptor == descriptors.end())
        continue;
      captures.push_back({path.str(), descriptor->second});
    }
    if (returns) {
      writtenDescriptors[function].insert(path);
      result.wholeWrittenDescriptors[function].insert(path);
    }
    if ((visible || retained) && !writes.empty())
      recordPublication(function, getDebugName(variable));
  }

  // A subroutine-local static is part of the callee ABI, but a local that the
  // callee itself writes is scratch state rather than a caller-visible input.
  // Do not propagate it into an enclosing continuous or wildcard process's
  // implicit sensitivity set; otherwise a read-modify-write loop variable can
  // make the caller retrigger itself forever at the same simulation time.
  for (const PreparedUnit &unit : analysisUnits.units)
    for (const auto &path : subroutineLocalDescriptors[unit.source])
      if (writtenDescriptors[unit.source].contains(path.getKey())) {
        result.readDescriptors[unit.source].erase(path.getKey());
        procedureReads[unit.source].erase(path.getKey());
      }

  auto hasWritableReference = [](Operation *callee) {
    return isa_and_nonnull<semantic::SVSubroutineSymbolOp>(callee) &&
           llvm::any_of(getChildren(callee), [](Operation *child) {
             auto formal = dyn_cast<semantic::SVFormalArgumentSymbolOp>(child);
             return formal &&
                    formal.getDirection() ==
                        semantic::SVArgumentDirection::Ref &&
                    !formal.getIsConst().value_or(false);
           });
  };
  // Keep each binding, even for repeated calls to the same function.
  // A write can reach another ref, an automatic copy or shared storage.
  struct RefBinding {
    Operation *formal, *caller, *actual;
  };
  llvm::DenseMap<Operation *, SmallVector<RefBinding, 1>> refBindings;
  auto bindReferences = [&](Operation *caller, Operation *target,
                            semantic::SVCallExpressionOp call) {
    auto formals = getFormals(target);
    auto actuals = getChildren(call);
    // The receiver, if present, precedes the actual arguments.
    auto arguments =
        ArrayRef(actuals).take_back(std::min(formals.size(), actuals.size()));
    for (auto [index, formal] : llvm::enumerate(formals)) {
      if (formal.getDirection() != semantic::SVArgumentDirection::Ref ||
          formal.getIsConst().value_or(false))
        continue;
      Operation *base = index < arguments.size() ? arguments[index] : nullptr;
      while (isa_and_nonnull<semantic::SVElementSelectExpressionOp,
                             semantic::SVRangeSelectExpressionOp,
                             semantic::SVMemberAccessExpressionOp>(base) &&
             selectsPart(base))
        base = getChildren(base).front();
      auto symbol =
          base ? base->getAttrOfType<SymbolRefAttr>("referenced_symbol")
               : SymbolRefAttr{};
      Operation *actual =
          symbol ? semanticSymbols.lookup(symbol.getLeafReference()) : nullptr;
      if (auto merged = getMergedFormalVariable(actual))
        actual = merged;
      if (actual && !selectsThroughHandle(base)) {
        if (hasResolver)
          rebound.insert(actual);
        if (isPrivateFunctionVariable(actual, caller))
          continue;
        if (auto passed = dyn_cast<semantic::SVFormalArgumentSymbolOp>(actual);
            passed && !isStaticFormal(passed) &&
            passed.getDirection() != semantic::SVArgumentDirection::Ref &&
            getOwningSubroutine(passed) == caller)
          continue;
      } else {
        actual = nullptr;
      }
      refBindings[target].push_back({formal, caller, actual});
    }
  };
  // The calls that pass a variable to a ref argument.
  SmallVector<semantic::SVCallExpressionOp> referenceCalls;
  llvm::DenseMap<Operation *, SmallVector<Operation *>> callEdges;
  // A call through a virtual interface runs the subroutine of one instance
  // (IEEE 1800-2023 25.9), so what that of another writes is not certain.
  llvm::DenseSet<std::pair<Operation *, Operation *>> uncertainCalls;
  // randomize() runs the hooks of the class that the object has (18.6.2), so
  // another class's hook, or that of an object it may contain, may not run.
  llvm::DenseSet<std::pair<Operation *, Operation *>> conditionalCalls;
  // For each randomize() call of a unit, the own hooks of each class that the
  // object may have. What each class's hooks write, the call writes.
  llvm::DenseMap<Operation *,
                 SmallVector<SmallVector<SmallVector<Operation *>>>>
      randomizeHooks;
  // Whether a call may write the storage that its argument names.
  auto writesActual = [&](semantic::SVCallExpressionOp call) {
    if (hasWritableReference(
            analysisUnits.resolveDirectCallee(call, semanticSymbols)))
      return true;
    auto candidates = analysisUnits.resolveVirtualInterfaceCallees(call);
    return !candidates.empty() &&
           hasWritableReference(candidates.front()->source);
  };
  // A virtual interface formal names the instance selected by its actual
  // argument (25.9). Keep the caller so separate expressions calling the
  // same function do not inherit each other's bindings.
  llvm::DenseMap<Operation *, SmallVector<std::pair<StringRef, Operation *>>>
      interfaceActuals;
  // A call of super.f() runs that method whatever class the object has (8.15).
  // These are the callees that the caller doesn't also call otherwise.
  llvm::DenseSet<std::pair<Operation *, Operation *>> superCalls;
  llvm::DenseSet<std::pair<Operation *, Operation *>> dispatchedCalls;
  // The calls that a unit makes only to solve the constraints of a class, to
  // sample a covergroup or in the action of an immediate assertion.
  llvm::DenseSet<std::pair<Operation *, Operation *>> objectCalls;
  // A function called both through a virtual handle and by hierarchy still
  // contributes its instance signals through the hierarchical call (25.9).
  llvm::DenseMap<std::pair<Operation *, Operation *>, StringRef> virtualOnly;
  // Position zero is the receiver, the other positions are the formals
  // in declaration order. Distinguish all call sites, including calls of
  // the same helper with different handles.
  llvm::DenseMap<Operation *, llvm::SmallSetVector<unsigned, 2>> objectWrites;
  llvm::DenseMap<std::pair<Operation *, Operation *>,
                 SmallVector<semantic::SVCallExpressionOp, 1>>
      objectSites;
  auto isInstanceMethod = [](semantic::SVSubroutineSymbolOp subroutine) {
    return getOwningClass(subroutine) &&
           !subroutine.getIsStatic().value_or(false);
  };
  auto recordObjectWrite = [&](Operation *unit, Operation *base) {
    auto method = dyn_cast<semantic::SVSubroutineSymbolOp>(unit);
    if (!base && method && isInstanceMethod(method))
      return objectWrites[unit].insert(0);
    if (isa_and_nonnull<semantic::SVNewClassExpressionOp>(base))
      return false;
    if (isa_and_nonnull<semantic::SVNamedValueExpressionOp>(base)) {
      auto binding = getBindingReference(base);
      if (binding && method && method.getThisVariablePath() == binding->path)
        return objectWrites[unit].insert(0);
      Operation *symbol =
          binding && binding->symbol
              ? semanticSymbols.lookup(binding->symbol.getLeafReference())
              : nullptr;
      if (symbol && !rebound.contains(symbol)) {
        if (privateObjects.contains(symbol))
          return false;
        if (auto merged = getMergedFormalVariable(symbol))
          symbol = merged;
        if (method && !rebound.contains(symbol))
          for (auto [i, formal] : llvm::enumerate(getFormals(unit)))
            if (formal == symbol)
              return objectWrites[unit].insert(i + 1);
      }
    }
    // A returned handle, an alias or a handle read from another object
    // may refer to an object of the caller.
    return result.writesThroughHandle.insert(unit).second;
  };
  // The constructed covergroups, the subroutines that their expressions call,
  // as super.f() or not, each with one of the calls, the objects that they
  // construct, and a call of theirs that runs foreign code.
  llvm::SetVector<Operation *> sampledCovergroups;
  llvm::MapVector<llvm::PointerIntPair<Operation *, 1, bool>, Operation *>
      sampledCalls;
  SmallVector<semantic::SVNewClassExpressionOp> sampledConstructions;
  Operation *sampledForeignCall = nullptr;
  for (const PreparedUnit &unit : analysisUnits.units) {
    llvm::SmallDenseSet<Operation *> targets;
    Operation *caller = unit.source;
    auto recordCall = [&](semantic::SVCallExpressionOp call) {
      const bool isSuper = call.getIsSuperClass() && !call.getHasThisClass();
      auto addTarget = [&](Operation *target) {
        if (caller != unit.source) {
          sampledCalls.try_emplace({target, isSuper}, call);
          return false;
        }
        // Net delays exclude every DPI import. Only a context import can
        // also call back into SystemVerilog (35.5.3).
        if (auto fn = dyn_cast<semantic::SVSubroutineSymbolOp>(target);
            fn && fn.getIsDpiImport().value_or(false)) {
          result.mayNotRunInNetDelay.insert(caller);
          result.disallowedNetDelaySubroutines.try_emplace(caller, fn);
        }
        recordForkedCall(call, caller, target);
        if (hasResolver)
          objectSites[{caller, target}].push_back(call);
        return targets.insert(target).second;
      };
      Operation *target =
          analysisUnits.resolveDirectCallee(call, semanticSymbols);
      if (target && !overrides.empty() && !isForked(call, caller) &&
          call.getArgumentCount()) {
        auto formals = getFormals(target);
        auto actuals = getChildren(call);
        auto arguments = ArrayRef(actuals).take_back(
            std::min(formals.size(), actuals.size()));
        for (auto [formal, actual] : llvm::zip(formals, arguments))
          if (auto type = formal.getSemanticType();
              type && isa<semantic::VirtualInterfaceType>(*type))
            interfaceActuals[caller].emplace_back(getHierarchyName(formal),
                                                  actual);
      }
      if (target && addTarget(target))
        callEdges[caller].push_back(target);
      if (target)
        conditionalCalls.erase({caller, target});
      if (target && !isSuper) {
        dispatchedCalls.insert({caller, target});
        superCalls.erase({caller, target});
      } else if (target && !dispatchedCalls.contains({caller, target})) {
        superCalls.insert({caller, target});
      }
      SmallVector<const PreparedVirtualInterfaceCallee *> candidates =
          analysisUnits.resolveVirtualInterfaceCallees(call);
      if (target && candidates.empty() && getInterfaceMemberOwner(target))
        virtualOnly[{caller, target}] = {};
      for (const PreparedVirtualInterfaceCallee *candidate : candidates) {
        if (auto owner = getInterfaceMemberOwner(candidate->dispatchSource))
          virtualOnly.try_emplace({caller, candidate->source},
                                  getHierarchyName(owner));
        if (addTarget(candidate->source))
          callEdges[caller].push_back(candidate->source);
        if (candidates.size() > 1)
          uncertainCalls.insert({caller, candidate->source});
      }
      if (hasWritableReference(target) ||
          (!candidates.empty() &&
           hasWritableReference(candidates.front()->source))) {
        result.passesWritableReference.insert(caller);
        referenceCalls.push_back(call);
        if (target)
          bindReferences(caller, target, call);
        for (const auto *candidate : candidates)
          if (candidate->source != target)
            bindReferences(caller, candidate->source, call);
      }
      // A resolved subroutine runs foreign code only through its own calls,
      // which the closure below propagates; a built-in system call or method
      // runs none.
      auto subroutine =
          dyn_cast_or_null<semantic::SVSubroutineSymbolOp>(target);
      bool foreign =
          call.getIsUserSystemTask() ||
          (subroutine
               ? subroutine.getIsDpiImport().value_or(false) &&
                     subroutine.getIsDpiContext().value_or(false)
               : !target && candidates.empty() && !call.getIsSystemCall() &&
                     !call.getIsBuiltinMethod());
      if (foreign && caller == unit.source)
        result.mayRunForeignCode.insert(caller);
      else if (foreign)
        sampledForeignCall = call;
      if (caller == unit.source &&
          call.getReferencedPath().value_or("").starts_with("std::process::"))
        result.mayNotRunInNetDelay.insert(caller);
      auto findHook = [&](sim::RandomizeHookAttr hook) -> Operation * {
        return hook
                   ? semanticSymbols.lookup(hook.getSource().getLeafReference())
                   : nullptr;
      };
      auto addRandomizeHook = [&](sim::RandomizeHookAttr hook) {
        Operation *source = findHook(hook);
        if (source && addTarget(source)) {
          callEdges[caller].push_back(source);
          conditionalCalls.insert({caller, source});
        }
      };
      addRandomizeHook(sim::get<sim::metadata::RandomPreHook>(call));
      addRandomizeHook(sim::get<sim::metadata::RandomPostHook>(call));
      if ((sim::has<sim::metadata::Randomize>(call) ||
           sim::has<sim::metadata::RandomizeDispatch>(call) ||
           sim::has<sim::metadata::RandomizeNestedDispatch>(call)) &&
          !isRandomizeAlternative(call)) {
        SmallVector<SmallVector<Operation *>> &classes =
            randomizeHooks[caller].emplace_back();
        for (semantic::SVCallExpressionOp plan : getRandomizePlans(call)) {
          SmallVector<Operation *> &hooks = classes.emplace_back();
          for (auto step = plan;;
               step = step->getParentOfType<semantic::SVCallExpressionOp>()) {
            for (auto hook : {sim::get<sim::metadata::RandomPreHook>(step),
                              sim::get<sim::metadata::RandomPostHook>(step)})
              if (Operation *source = findHook(hook))
                hooks.push_back(source);
            if (step == call)
              break;
          }
        }
      }
      if (auto nestedHooks = sim::get<sim::metadata::RandomNestedHooks>(call))
        for (auto nested :
             nestedHooks.getAsRange<sim::RandomNestedHooksAttr>()) {
          addRandomizeHook(nested.getPre());
          addRandomizeHook(nested.getPost());
        }
    };
    auto inUnevaluatedQuery = [&](Operation *nested) {
      for (Operation *parent = nested->getParentOp();
           parent && parent != unit.source; parent = parent->getParentOp())
        if (isConstantSizeQueryCall(parent))
          return true;
      return false;
    };
    walkExecutedCode(unit, [&](semantic::SVCallExpressionOp call) {
      if (!addsNoSensitivity(call, unit.source) && !inUnevaluatedQuery(call))
        recordCall(call);
    });
    size_t ownCalls = callEdges[unit.source].size();
    walkExecutedCode(unit, [&](semantic::SVCallExpressionOp call) {
      if (addsNoSensitivity(call, unit.source) && !inUnevaluatedQuery(call))
        recordCall(call);
    });
    // A unit that samples a covergroup calls the functions that its
    // coverpoints name (IEEE 1800-2023 19.5).
    walkSampledCovergroups(unit, [&](semantic::SVCovergroupTypeOp covergroup) {
      walkSampledCode(covergroup, [&](Operation *nested) {
        if (auto call = dyn_cast<semantic::SVCallExpressionOp>(nested))
          recordCall(call);
      });
    });
    walkConstructedBins(unit, [&](Operation *nested) {
      if (auto call = dyn_cast<semantic::SVCallExpressionOp>(nested))
        recordCall(call);
    });
    for (Operation *target :
         ArrayRef<Operation *>(callEdges[unit.source]).drop_front(ownCalls))
      objectCalls.insert({unit.source, target});
    // What a covergroup can call and name at a sample. A unit can construct it
    // before another one samples it, or an event does.
    walkConstructedCovergroups(unit, [&](semantic::SVCovergroupTypeOp group) {
      visitCovergroupFamily(group, [&](semantic::SVCovergroupTypeOp member) {
        while (member && sampledCovergroups.insert(member)) {
          caller = member;
          walkSampledCode(member, [&](Operation *expression) {
            if (auto call = dyn_cast<semantic::SVCallExpressionOp>(expression))
              recordCall(call);
            if (auto construct =
                    dyn_cast<semantic::SVNewClassExpressionOp>(expression))
              sampledConstructions.push_back(construct);
            for (StringRef path : {StringRef("referenced_path"),
                                   StringRef(clockingSourcePathAttrName),
                                   StringRef(clockingEventPathAttrName),
                                   StringRef(clockingEventRawPathAttrName)})
              if (auto value = expression->getAttrOfType<StringAttr>(path))
                if (Operation *formal = staticFormals.lookup(value.getValue()))
                  formalUses.push_back(
                      {formal, expression, caller, /*observed=*/true});
          });
          auto base = cov::get<cov::BaseGroup>(member);
          member = base ? covergroupsByType.lookup(base.getValue())
                        : semantic::SVCovergroupTypeOp{};
        }
      });
    });
  }
  // Collect writes after all calls have identified writable ref arguments.
  if (hasResolver)
    for (const PreparedUnit &unit : analysisUnits.units)
      walkExecutedCode(unit, [&](Operation *expression) {
        if (!isa<semantic::SVNamedValueExpressionOp,
                 semantic::SVMemberAccessExpressionOp>(expression))
          return;
        auto reference =
            expression->getAttrOfType<SymbolRefAttr>("referenced_symbol");
        auto property = dyn_cast_or_null<semantic::SVClassPropertySymbolOp>(
            reference ? semanticSymbols.lookup(reference.getLeafReference())
                      : nullptr);
        if (!property ||
            property.getLifetime() == semantic::SVVariableLifetime::Static ||
            !mayWriteProperty(expression, writesActual))
          return;
        recordObjectWrite(unit.source,
                          isa<semantic::SVMemberAccessExpressionOp>(expression)
                              ? getChildren(expression).front()
                              : nullptr);
      });
  // A member reached through a virtual interface handle is the member of
  // whichever instance the handle selects (IEEE 1800-2023 25.9). A caller of
  // the unit watches it in each instance.
  llvm::DenseMap<Operation *, SmallVector<std::pair<Operation *, std::string>>>
      virtualReceivers;
  llvm::DenseMap<Operation *, llvm::StringSet<>> virtualProcedureReads;
  for (const PreparedUnit &unit : analysisUnits.units)
    walkExecutedCode(unit, [&](semantic::SVMemberAccessExpressionOp access) {
      // A read of a clocking input depends on its sampled value (14.13).
      auto recordMemberRead = [&](StringRef key, bool selectsTarget = false) {
        result.virtualInterfaceReadMembers[unit.source].insert(key);
        if (auto uses = forkedUses.find(unit.source); uses != forkedUses.end())
          (isForked(access, unit.source) ? uses->second.forkedMembers
                                         : uses->second.ownMembers)
              .insert(key);
        if (selectsTarget || addsNoSensitivity(access, unit.source))
          return;
        if (!overrides.empty() && !isForked(access, unit.source)) {
          virtualReceivers[unit.source].emplace_back(
              getChildren(access).front(), key.str());
        }
        virtualProcedureReads[unit.source].insert(key);
        if (keepsReadWindows(unit.source))
          recordReadWindow(unit.source, access, key);
      };
      if (auto sample = getVirtualInterfaceClockingSampleKey(access)) {
        if (!isWriteOnly(access))
          recordMemberRead(*sample);
        return;
      }
      std::optional<std::string> key = getVirtualInterfaceMemberKey(access);
      if (!key)
        return;
      // A function whose code doesn't name its return variable returns no value
      // that other code gives to it (13.4.1).
      if (interfaceReturnVariables.contains(*key)) {
        emitError(getSemanticLocation(access))
            << "the return variable of a static function can't be named "
               "through a virtual interface";
        invalid = true;
        return;
      }
      if (isWrittenReferenceUse(access)) {
        (getWriteExtent(access) == WriteExtent::Whole
             ? result.virtualInterfaceWholeWrittenMembers
             : result.virtualInterfacePartWrittenMembers)[unit.source]
            .insert(*key);
        if (isNonblockingWriteUse(access))
          result.virtualInterfaceNonblockingWrittenMembers[unit.source].insert(
              *key);
      }
      if (!isWriteOnly(access))
        recordMemberRead(*key);
      else if (selectsThroughHandle(access))
        recordMemberRead(*key, /*selectsTarget=*/true);
    });
  if (invalid)
    return failure();

  // An extern fork/join stub is a compile-time-generated task whose body calls
  // every provider concurrently. Model those synthetic edges before capture
  // closure so callers retain the exact aggregate read/write contract without
  // adding semantic call nodes or a runtime dispatch inventory.
  for (const auto &aggregation : analysisUnits.externForkJoinTargets) {
    auto &targets = callEdges[aggregation.first];
    llvm::SmallPtrSet<Operation *, 8> seenTargets;
    for (Operation *target : targets)
      seenTargets.insert(target);
    for (Operation *provider : aggregation.second)
      if (seenTargets.insert(provider).second)
        targets.push_back(provider);
  }

  // Tasks whose ref formals share one ABI: the implementations a virtual
  // interface call can reach, the providers behind an extern fork/join stub,
  // and a task that is passed a ref formal of another one.
  llvm::DenseMap<Operation *, SmallVector<Operation *>> sharesReferenceABI;
  for (const PreparedUnit &unit : analysisUnits.units)
    walkExecutedCode(unit, [&](semantic::SVCallExpressionOp call) {
      SmallVector<Operation *> targets;
      for (const PreparedVirtualInterfaceCallee *candidate :
           analysisUnits.resolveVirtualInterfaceCallees(call))
        targets.push_back(candidate->source);
      if (targets.empty())
        if (Operation *direct =
                analysisUnits.resolveDirectCallee(call, semanticSymbols))
          targets.push_back(direct);
      if (targets.empty())
        return;
      Operation *target = targets.front();
      auto task = dyn_cast<semantic::SVSubroutineSymbolOp>(target);
      if (!task ||
          task.getSubroutineKind() != semantic::SVSubroutineKind::Task ||
          isInstanceMethod(task))
        return;
      for (Operation *other : ArrayRef(targets).drop_front()) {
        sharesReferenceABI[target].push_back(other);
        sharesReferenceABI[other].push_back(target);
      }
      SmallVector<semantic::SVFormalArgumentSymbolOp> formals;
      for (Operation *child : getChildren(task))
        if (auto formal = dyn_cast<semantic::SVFormalArgumentSymbolOp>(child))
          formals.push_back(formal);
      SmallVector<Operation *> actuals = getChildren(call);
      // A call through a handle or a virtual interface lists it first.
      if (call.getHasThisClass() && actuals.size() == formals.size() + 1)
        actuals.erase(actuals.begin());
      if (actuals.size() != formals.size())
        return;
      for (auto [actual, formal] : llvm::zip_equal(actuals, formals)) {
        if (formal.getDirection() != semantic::SVArgumentDirection::Ref)
          continue;
        // IEEE 1800-2017 6.22.2(c) makes differently shaped packed types
        // equivalent when width, state domain, and source signedness match.
        // A direct task's typed-pointer fast path cannot express that view,
        // so use the general opaque argument-reference ABI only for tasks
        // that need it. Exact-type calls retain the zero-cost direct ABI.
        auto actualSemantic = actual->getAttrOfType<TypeAttr>("semantic_type");
        std::optional<Type> formalSemantic = formal.getSemanticType();
        if (actualSemantic && formalSemantic &&
            actualSemantic.getValue() != *formalSemantic) {
          FailureOr<Type> actualType = queryNormalizedSemanticType(actual);
          FailureOr<Type> formalType = queryNormalizedSemanticType(formal);
          if (succeeded(actualType) && succeeded(formalType) &&
              *actualType != *formalType &&
              sim::haveCompatibleArgumentRefLayout(*actualType, *formalType)) {
            result.indirectRefTasks.insert(target);
            return;
          }
        }
        // Storage of an untagged union with four-state members can hold X and Z
        // bits that the two-state parts of an actual read as zeros (6.11.2),
        // which a direct reference to a part does not reach.
        FailureOr<Type> referenced = queryNormalizedSemanticType(actual);
        bool twoState = succeeded(referenced) && hasTwoStateBits(*referenced);
        // An element of a dynamic container, also a fixed-array element or
        // member inside one, is not direct storage, nor is a class property,
        // also one named inside a method, or a member reached through a
        // virtual interface (13.5.2).
        Operation *node = actual;
        while (isa<semantic::SVElementSelectExpressionOp,
                   semantic::SVRangeSelectExpressionOp,
                   semantic::SVMemberAccessExpressionOp>(node)) {
          SmallVector<Operation *> selection = getChildren(node);
          if (selection.empty())
            break;
          Operation *child = node;
          node = selection.front();
          FailureOr<Type> base = queryNormalizedSemanticType(node);
          if (succeeded(base) &&
              isa<sim::DynamicArrayType, sim::QueueType, sim::AssocArrayType,
                  sim::ClassHandleType, sim::VirtualInterfaceType>(*base)) {
            result.indirectRefTasks.insert(target);
            return;
          }
          // An out-of-bounds element of an unpacked array whose element type
          // has an explicit default reads as that default through ref too
          // (IEEE 1800-2023 7.2.2, 7.4.5 Table 7-1, 13.5.2).
          if (isa<semantic::SVElementSelectExpressionOp>(child) &&
              succeeded(base) && isa<sim::UnpackedArrayType>(*base)) {
            FailureOr<Type> element = queryNormalizedSemanticType(child);
            if (succeeded(element) && analysis::hasExplicitDefault(*element)) {
              result.indirectRefTasks.insert(target);
              return;
            }
          }
          if (twoState && succeeded(base))
            if (auto choice = dyn_cast<sim::UnpackedUnionType>(*base);
                choice && !choice.getIsTagged() &&
                sim::containsFourStateLeaf(choice)) {
              result.indirectRefTasks.insert(target);
              return;
            }
        }
        auto named = dyn_cast<semantic::SVNamedValueExpressionOp>(node);
        auto reference =
            named ? named->getAttrOfType<SymbolRefAttr>("referenced_symbol")
                  : SymbolRefAttr{};
        Operation *symbol =
            reference ? sourceSymbols.lookupSymbolIn(
                            call->getParentOfType<ModuleOp>(), reference)
                      : nullptr;
        if (auto property =
                dyn_cast_or_null<semantic::SVClassPropertySymbolOp>(symbol);
            property &&
            property.getLifetime() != semantic::SVVariableLifetime::Static) {
          result.indirectRefTasks.insert(target);
          return;
        }
        // A ref formal passed on is reached the way its own subroutine gets
        // it: always through an argument reference in a function or instance
        // method, and otherwise as the callers of that task decide.
        auto passed =
            dyn_cast_or_null<semantic::SVFormalArgumentSymbolOp>(symbol);
        auto owner =
            passed &&
                    passed.getDirection() == semantic::SVArgumentDirection::Ref
                ? passed->getParentOfType<semantic::SVSubroutineSymbolOp>()
                : semantic::SVSubroutineSymbolOp{};
        if (!owner)
          continue;
        if (owner.getSubroutineKind() != semantic::SVSubroutineKind::Task ||
            isInstanceMethod(owner)) {
          result.indirectRefTasks.insert(target);
          return;
        }
        sharesReferenceABI[owner].push_back(target);
      }
    });

  // An indirect ref actual reaches each provider through the aggregator. Give
  // every provider the same general argument-reference ABI as the stub so a
  // branch can forward the captured element reference without narrowing it.
  for (const auto &aggregation : analysisUnits.externForkJoinTargets)
    llvm::append_range(sharesReferenceABI[aggregation.first],
                       aggregation.second);
  SmallVector<Operation *> indirectTasks(result.indirectRefTasks.begin(),
                                         result.indirectRefTasks.end());
  while (!indirectTasks.empty())
    for (Operation *task :
         sharesReferenceABI.lookup(indirectTasks.pop_back_val()))
      if (result.indirectRefTasks.insert(task).second)
        indirectTasks.push_back(task);

  auto resolveClass = [&](semantic::SVNewClassExpressionOp construct)
      -> semantic::SVClassTypeOp {
    if (construct.getIsSuperClass()) {
      auto owner = construct->getParentOfType<semantic::SVClassTypeOp>();
      if (!owner || !owner.getBaseClass())
        return {};
      auto handle = dyn_cast<semantic::ClassHandleType>(*owner.getBaseClass());
      auto found =
          handle
              ? classesBySymbol.find(handle.getClassName().getLeafReference())
              : classesBySymbol.end();
      return found == classesBySymbol.end() ? semantic::SVClassTypeOp{}
                                            : found->second;
    }
    auto type = construct->getAttrOfType<TypeAttr>("semantic_type");
    auto handle = type ? dyn_cast<semantic::ClassHandleType>(type.getValue())
                       : semantic::ClassHandleType{};
    auto found =
        handle ? classesBySymbol.find(handle.getClassName().getLeafReference())
               : classesBySymbol.end();
    return found == classesBySymbol.end() ? semantic::SVClassTypeOp{}
                                          : found->second;
  };
  auto addEdge = [&](Operation *source, Operation *target) {
    if (!source || !target)
      return;
    auto &targets = callEdges[source];
    if (!llvm::is_contained(targets, target))
      targets.push_back(target);
  };
  auto mergeConstantCaptures = [&](Operation *destination, Operation *source) {
    auto &constants = result.constants[destination];
    llvm::StringSet<> seen;
    for (const PreparedConstant &constant : constants)
      seen.insert(constant.path);
    for (const PreparedConstant &constant : result.constants[source])
      if (seen.insert(constant.path).second)
        constants.push_back(constant);
  };
  auto mergeDescriptorCaptures = [&](Operation *destination,
                                     Operation *source) {
    auto &captures = result.descriptors[destination];
    llvm::StringSet<> seen;
    for (const auto &capture : captures)
      seen.insert(capture.first);
    for (const auto &capture : result.descriptors[source])
      if (seen.insert(capture.first).second)
        captures.push_back(capture);
  };

  // Constructor execution includes the base constructor first and then every
  // declaration-order instance-property initializer. Model both lifecycle
  // edges explicitly because neither is necessarily nested under the
  // semantic constructor operation.
  // The constructor itself runs both, also if code that it forks constructs an
  // object of the same class.
  auto addOwnEdge = [&](Operation *constructor, Operation *target) {
    addEdge(constructor, target);
    if (auto uses = forkedUses.find(constructor); uses != forkedUses.end())
      uses->second.ownCalls.insert(target);
  };
  for (semantic::SVClassTypeOp classType : classSources) {
    Operation *constructor = constructorSources.lookup(classType);
    if (!constructor)
      continue;
    if (std::optional<Type> baseType = classType.getBaseClass()) {
      auto handle = dyn_cast<semantic::ClassHandleType>(*baseType);
      auto found =
          handle
              ? classesBySymbol.find(handle.getClassName().getLeafReference())
              : classesBySymbol.end();
      if (found != classesBySymbol.end())
        addOwnEdge(constructor, constructorSources.lookup(found->second));
    }
    for (Operation *code : constructorCode[classType]) {
      addOwnEdge(constructor, code);
      // This code is cloned into the constructor rather than called as an
      // independent unit. Its bindings must therefore be present on the
      // constructor that lowers the cloned expression.
      mergeDescriptorCaptures(constructor, code);
      mergeConstantCaptures(constructor, code);
    }
  }

  // A childless new-class expression invokes a synthesized constructor and
  // therefore has no semantic call operation from which to infer an edge.
  // Explicit constructor calls are harmlessly deduplicated here as well.
  for (const PreparedUnit &unit : analysisUnits.units)
    walkExecutedCode(unit, [&](semantic::SVNewClassExpressionOp construct) {
      semantic::SVClassTypeOp classType = resolveClass(construct);
      Operation *constructor =
          classType ? constructorSources.lookup(classType) : nullptr;
      if (!constructor)
        return;
      addEdge(unit.source, constructor);
      recordForkedCall(construct, unit.source, constructor);
    });

  SmallVector<std::pair<Operation *, Operation *>> virtualOverrideEdges;
  for (semantic::SVClassTypeOp classType : classSources)
    for (Operation *child : getChildren(classType)) {
      semantic::SVSubroutineSymbolOp method = getClassMethod(child);
      if (!method || !method.getIsVirtual().value_or(false) ||
          !method.getOverrideSymbol())
        continue;
      auto overridden =
          semanticSymbols.find(method.getOverrideSymbol()->getLeafReference());
      if (overridden != semanticSymbols.end())
        virtualOverrideEdges.emplace_back(method, overridden->second);
    }
  // A call through an interface class reaches the method of the same name that
  // the object's class declares or inherits (IEEE 1800-2023 8.26), which names
  // no overridden method for the interface's prototype.
  auto resolveClassType = [&](Type type) {
    auto handle = dyn_cast<semantic::ClassHandleType>(type);
    return handle ? classesBySymbol.lookup(
                        handle.getClassName().getLeafReference())
                  : semantic::SVClassTypeOp{};
  };
  for (semantic::SVClassTypeOp classType : classSources) {
    if (classType.getIsInterface())
      continue;
    llvm::SetVector<Operation *> interfaces;
    SmallVector<semantic::SVClassTypeOp> bases;
    auto addInterfaces = [&](semantic::SVClassTypeOp source) {
      for (Attribute attribute : source.getImplementedInterfaces())
        if (auto type = dyn_cast<TypeAttr>(attribute))
          if (semantic::SVClassTypeOp interface =
                  resolveClassType(type.getValue()))
            interfaces.insert(interface);
    };
    for (semantic::SVClassTypeOp current = classType; current;) {
      bases.push_back(current);
      addInterfaces(current);
      std::optional<Type> base = current.getBaseClass();
      current = base ? resolveClassType(*base) : semantic::SVClassTypeOp{};
    }
    if (interfaces.empty())
      continue;
    llvm::StringMap<Operation *> methods;
    for (semantic::SVClassTypeOp base : bases)
      for (Operation *child : getChildren(base))
        if (semantic::SVSubroutineSymbolOp method = getClassMethod(child))
          methods.try_emplace(method.getName().value_or(""), method);
    // An interface class lists the interface classes it extends.
    for (size_t index = 0; index < interfaces.size(); ++index) {
      auto interface = cast<semantic::SVClassTypeOp>(interfaces[index]);
      addInterfaces(interface);
      for (Operation *child : getChildren(interface))
        if (semantic::SVSubroutineSymbolOp prototype = getClassMethod(child))
          if (Operation *method =
                  methods.lookup(prototype.getName().value_or("")))
            virtualOverrideEdges.emplace_back(method, prototype);
    }
  }

  result.unknownBitReferences =
      findUnknownBitReferences(unionPorts, referenceCalls, analysisUnits,
                               semanticSymbols, virtualOverrideEdges);

  // What the expressions of covergroups can run (IEEE 1800-2023 19.5), each
  // with the call in a covergroup that leads to it. A sample runs at any point
  // of other code, so it neither names the argument of a static function nor
  // calls a function whose argument other code names.
  llvm::DenseMap<Operation *, Operation *> sampledBy;
  if (!sampledCalls.empty() || !sampledConstructions.empty() ||
      sampledForeignCall) {
    llvm::DenseMap<Operation *, SmallVector<Operation *>> overrides;
    for (auto [method, overridden] : virtualOverrideEdges)
      overrides[overridden].push_back(method);
    SmallVector<Operation *> pending;
    llvm::DenseSet<Operation *> dispatched;
    // The object of a call may have any class that overrides the method.
    auto reach = [&](Operation *target, Operation *call, bool dispatches) {
      SmallVector<Operation *> methods{target};
      for (size_t index = 0; index != methods.size(); ++index) {
        Operation *method = methods[index];
        if (sampledBy.try_emplace(method, call).second)
          pending.push_back(method);
        if (dispatches && dispatched.insert(method).second)
          llvm::append_range(methods, overrides.lookup(method));
      }
    };
    // Foreign code can call each exported function (35.5.3).
    bool reachesExports = false;
    auto reachExports = [&](Operation *call) {
      if (std::exchange(reachesExports, true))
        return;
      for (const PreparedUnit &unit : analysisUnits.units)
        if (unit.source->hasAttr("dpi_export_c_identifier"))
          reach(unit.source, call, /*dispatches=*/false);
    };
    for (auto [callee, call] : sampledCalls)
      reach(callee.getPointer(), call, /*dispatches=*/!callee.getInt());
    // This runs the initializers of the properties too, also without an own
    // constructor of the class (8.7).
    for (semantic::SVNewClassExpressionOp construct : sampledConstructions)
      if (semantic::SVClassTypeOp classType = resolveClass(construct))
        if (Operation *constructor = constructorSources.lookup(classType))
          reach(constructor, construct, /*dispatches=*/false);
    if (sampledForeignCall)
      reachExports(sampledForeignCall);
    while (!pending.empty()) {
      Operation *source = pending.pop_back_val();
      Operation *call = sampledBy.lookup(source);
      for (Operation *target : callEdges.lookup(source))
        reach(target, call,
              /*dispatches=*/!superCalls.contains({source, target}));
      if (result.mayRunForeignCode.contains(source))
        reachExports(call);
    }
  }
  // Nor does it name a static variable of a subroutine or a named block of an
  // interface through a virtual interface (25.9).
  if (!sampledCovergroups.empty()) {
    llvm::StringMap<Operation *> interfaceLocals;
    for (const auto &entry : semanticSymbols)
      if (isa<semantic::SVVariableSymbolOp, semantic::SVFormalArgumentSymbolOp>(
              entry.second))
        if (auto key = getInterfaceLocalKey(entry.second))
          interfaceLocals.try_emplace(*key, entry.second);
    bool refused = false;
    auto checkAccess = [&](Operation *sample,
                           semantic::SVMemberAccessExpressionOp access) {
      auto key = getVirtualInterfaceMemberKey(access);
      Operation *variable = key ? interfaceLocals.lookup(*key) : nullptr;
      if (!variable)
        return;
      InFlightDiagnostic diagnostic =
          emitError(getSemanticLocation(access))
          << "a covergroup sample can't name the variable '"
          << getInstanceMemberPath(variable)
          << "' of a static subroutine or a named block through a virtual "
             "interface";
      if (sample)
        diagnostic.attachNote(getSemanticLocation(sample))
            << "the sample calls the function here";
      refused = true;
    };
    if (!interfaceLocals.empty()) {
      for (Operation *covergroup : sampledCovergroups)
        walkSampledCode(
            cast<semantic::SVCovergroupTypeOp>(covergroup),
            [&](Operation *expression) {
              if (auto access = dyn_cast<semantic::SVMemberAccessExpressionOp>(
                      expression))
                checkAccess(nullptr, access);
            });
      for (const PreparedUnit &unit : analysisUnits.units)
        if (Operation *sample = sampledBy.lookup(unit.source))
          walkExecutedCode(unit,
                           [&](semantic::SVMemberAccessExpressionOp access) {
                             checkAccess(sample, access);
                           });
    }
    if (refused)
      return failure();
  }
  // Those whose value code outside of the subroutine can observe.
  llvm::DenseSet<Operation *> observedFormals;
  llvm::DenseSet<Operation *> refusedFormals;
  for (const FormalUse &use : formalUses) {
    Operation *subroutine = use.formal->getParentOp();
    auto owner = cast<semantic::SVSubroutineSymbolOp>(subroutine);
    auto sampled = sampledBy.find(use.unit);
    bool inCovergroup =
        use.use->getParentOfType<semantic::SVCovergroupTypeOp>() != nullptr;
    if (use.own) {
      if (sampled != sampledBy.end())
        continue;
    } else if (inCovergroup || sampled != sampledBy.end()) {
      // A task whose body names its argument keeps it in the variable, which a
      // coverpoint can read.
      if (inCovergroup &&
          !use.use->getParentOfType<semantic::SVSignalEventControlOp>() &&
          owner.getSubroutineKind() == semantic::SVSubroutineKind::Task &&
          llvm::any_of(result.descriptors[subroutine],
                       [&](const auto &capture) {
                         return capture.first == getHierarchyName(use.formal);
                       }))
        continue;
      if (refusedFormals.insert(use.formal).second) {
        InFlightDiagnostic diagnostic =
            emitError(getSemanticLocation(use.use))
            << "a covergroup sample can't name the argument '"
            << getDebugName(use.formal) << "' of the static subroutine '"
            << getDisplayHierarchyName(subroutine) << "'";
        if (!inCovergroup)
          diagnostic.attachNote(getSemanticLocation(sampled->second))
              << "the sample calls the function here";
      }
      continue;
    } else if (auto call = sampledBy.find(subroutine);
               call != sampledBy.end()) {
      if (refusedFormals.insert(use.formal).second) {
        InFlightDiagnostic diagnostic =
            emitError(getSemanticLocation(call->second))
            << "a covergroup sample can't call the static function '"
            << getDisplayHierarchyName(subroutine)
            << "', because other code names its argument '"
            << getDebugName(use.formal) << "'";
        diagnostic.attachNote(getSemanticLocation(use.use))
            << "the argument is named here";
      }
      continue;
    }
    result.sharedFormals.insert(use.formal);
    if (use.observed)
      observedFormals.insert(use.formal);
  }
  if (!refusedFormals.empty())
    return failure();
  // One such argument makes all arguments of its subroutine variables of the
  // design, inputs and outputs. Calls that overlap or recur then use the same
  // variable for each of them (6.21, 13.4.2).
  for (const PreparedUnit &unit : analysisUnits.units)
    if (isa<semantic::SVSubroutineSymbolOp>(unit.source)) {
      SmallVector<Operation *> formals =
          llvm::filter_to_vector(getChildren(unit.source), isStaticFormal);
      if (llvm::any_of(formals, [&](Operation *formal) {
            return result.sharedFormals.contains(formal);
          }))
        result.sharedFormals.insert_range(formals);
    }
  // A task that names its argument uses the variable for it anyway. Those of a
  // function that nothing else names need it only if a call can use the value
  // from an earlier one.
  SmallVector<Operation *> staticFunctions;
  for (const PreparedUnit &unit : analysisUnits.units)
    if (auto subroutine = dyn_cast<semantic::SVSubroutineSymbolOp>(unit.source);
        subroutine && unit.entryKind == sim::EntryKind::Function &&
        !subroutine.getIsDpiImport().value_or(false) &&
        llvm::any_of(getChildren(subroutine), [&](Operation *formal) {
          return isStaticFormal(formal) &&
                 !result.sharedFormals.contains(formal);
        }))
      staticFunctions.push_back(subroutine);
  if (!staticFunctions.empty()) {
    auto isInputCallArgument = [&](Operation *use) -> bool {
      auto call =
          dyn_cast_or_null<semantic::SVCallExpressionOp>(use->getParentOp());
      if (!call || call.getIsSystemCall() || call.getIsBuiltinMethod() ||
          call.getHasIteratorExpression() || call.getHasInlineConstraints())
        return false;
      SmallVector<Operation *> callees;
      if (Operation *direct =
              analysisUnits.resolveDirectCallee(call, semanticSymbols)) {
        callees.push_back(direct);
        for (auto [method, overridden] : virtualOverrideEdges)
          if (overridden == direct)
            callees.push_back(method);
      } else {
        for (const PreparedVirtualInterfaceCallee *candidate :
             analysisUnits.resolveVirtualInterfaceCallees(call))
          callees.push_back(candidate->source);
      }
      if (callees.empty())
        return false;
      SmallVector<Operation *> actuals = getChildren(call);
      auto found = llvm::find(actuals, use);
      if (found == actuals.end())
        return false;
      size_t index = found - actuals.begin();
      for (Operation *callee : callees) {
        auto subroutine =
            dyn_cast_or_null<semantic::SVSubroutineSymbolOp>(callee);
        if (!subroutine)
          return false;
        SmallVector<semantic::SVFormalArgumentSymbolOp> formals;
        for (Operation *child : getChildren(subroutine))
          if (auto formal = dyn_cast<semantic::SVFormalArgumentSymbolOp>(child))
            formals.push_back(formal);
        if (actuals.size() < formals.size())
          return false;
        size_t receivers = actuals.size() - formals.size();
        if (receivers > size_t(call.getHasThisClass()) || index < receivers)
          return false;
        if (formals[index - receivers].getDirection() !=
            semantic::SVArgumentDirection::In)
          return false;
      }
      return true;
    };
    llvm::DenseSet<Operation *> recursive =
        findRecursiveUnits(staticFunctions, callEdges, virtualOverrideEdges,
                           result.mayRunForeignCode, analysisUnits.units);
    for (Operation *function : staticFunctions)
      collectRetainedFormals(function, recursive.contains(function),
                             isWriteOnly, isInputCallArgument,
                             optimizePartialOutputs, result.retainedFormals);
  }
  // A call writes the arguments that others can use. A task has their storage
  // already if its body names them. It copies an output or inout from its
  // variable when it returns, which a call that overlaps can have written
  // (IEEE 1800-2023 13.3.1, 13.5.1).
  for (const PreparedUnit &unit : analysisUnits.units) {
    if (!isa<semantic::SVSubroutineSymbolOp>(unit.source))
      continue;
    for (Operation *formal : getChildren(unit.source)) {
      bool shared = result.sharedFormals.contains(formal);
      bool retained = !shared && result.retainedFormals.contains(formal);
      if (!shared && !retained &&
          (unit.entryKind != sim::EntryKind::Task || !isStaticFormal(formal) ||
           !copiesOut(formal)))
        continue;
      StringRef path = getHierarchyName(formal);
      auto descriptor = descriptors.find(path);
      if (retained && (descriptor == descriptors.end() ||
                       !isContextResolvableStorage(descriptor->second))) {
        emitError(getSemanticLocation(formal))
            << "a static function can't keep the value of its argument '"
            << getDebugName(formal) << "' between calls";
        return failure();
      }
      if (descriptor == descriptors.end()) {
        if (!shared)
          continue;
        emitError(getSemanticLocation(formal))
            << "a reference to the argument '"
            << cast<semantic::SVFormalArgumentSymbolOp>(formal)
                   .getName()
                   .value_or("")
            << "' of a static subroutine from outside of the subroutine is not "
               "supported for this type";
        return failure();
      }
      writtenDescriptors[unit.source].insert(path);
      result.wholeWrittenDescriptors[unit.source].insert(path);
      auto &captured = result.descriptors[unit.source];
      if (unit.entryKind == sim::EntryKind::Task &&
          llvm::none_of(captured, [&](const auto &capture) {
            return capture.first == path;
          }))
        captured.push_back({path.str(), descriptor->second});
      if (observedFormals.contains(formal))
        recordPublication(unit.source, getDebugName(formal));
    }
  }

  for (const PreparedUnit &unit : analysisUnits.units) {
    if (!isa<semantic::SVSubroutineSymbolOp>(unit.source))
      continue;
    if (result.mayNotRunInNetDelay.contains(unit.source) ||
        result.mayRunForeignCode.contains(unit.source))
      result.disallowedNetDelaySubroutines.try_emplace(unit.source,
                                                       unit.source);
  }

  for (const PreparedUnit &unit : analysisUnits.units)
    if (unit.entryKind == sim::EntryKind::Function ||
        unit.entryKind == sim::EntryKind::Task)
      result.contextStorageSources.insert(unit.source);
  for (const auto &constructor : constructorSources)
    result.contextStorageSources.insert(constructor.second);
  llvm::DenseMap<Operation *, sim::EntryKind> entryKinds;
  for (const PreparedUnit &unit : analysisUnits.units)
    entryKinds.try_emplace(unit.source, unit.entryKind);
  auto hasLexicalContinuousSensitivity = [&](Operation *source) {
    auto found = entryKinds.find(source);
    if (found == entryKinds.end())
      return false;
    return found->second == sim::EntryKind::Continuous ||
           found->second == sim::EntryKind::PortInput ||
           found->second == sim::EntryKind::PortOutput;
  };

  // A caller depends on each callee's capture contract. Propagate changes
  // backwards through that graph with a worklist instead of rescanning every
  // edge until a global fixed point. UVM has long virtual call chains; the
  // global scan revisited the entire library for every level in those chains.
  struct CaptureDependency {
    Operation *destination;
    size_t descriptorCursor = 0;
    size_t readCursor = 0;
    size_t containerReadCursor = 0;
    size_t writtenCursor = 0;
    size_t partWrittenCursor = 0;
    size_t wholeWrittenCursor = 0;
    size_t nonblockingWrittenCursor = 0;
    size_t virtualReadCursor = 0;
    size_t virtualPartWrittenCursor = 0;
    size_t virtualWholeWrittenCursor = 0;
    size_t virtualNonblockingWrittenCursor = 0;
    size_t procedureReadCursor = 0;
    size_t uncertainWrittenCursor = 0;
    size_t uncertainWrittenByMethodCursor = 0;
    size_t virtualProcedureReadCursor = 0;
    size_t uncertainWholeWrittenCursor = 0;
    size_t uncertainWholeWrittenByMethodCursor = 0;
    size_t uncertainVirtualWrittenCursor = 0;
    size_t uncertainVirtualWrittenByMethodCursor = 0;
    size_t familyWrittenCursor = 0;
    size_t familyWrittenByMethodCursor = 0;
    size_t familyVirtualWrittenCursor = 0;
    size_t familyVirtualWrittenByMethodCursor = 0;
  };
  llvm::DenseMap<Operation *, SmallVector<CaptureDependency>> dependents;
  auto addDependency = [&](Operation *destination, Operation *source) {
    if (destination == source)
      return;
    auto &destinations = dependents[source];
    if (llvm::none_of(destinations, [&](const CaptureDependency &dependency) {
          return dependency.destination == destination;
        }))
      destinations.push_back({destination});
  };
  // Every declaration in a virtual family shares one capture ABI.
  for (auto [method, overridden] : virtualOverrideEdges) {
    addDependency(method, overridden);
    addDependency(overridden, method);
    if (hasWritableReference(method))
      for (auto [formal, base] :
           llvm::zip(getFormals(method), getFormals(overridden)))
        if (formal.getDirection() == semantic::SVArgumentDirection::Ref)
          refBindings[method].push_back({formal, overridden, base});
  }
  // A call of a virtual method runs one declaration of the family, so what
  // the family writes is not certain to be written.
  llvm::DenseSet<Operation *> familyMembers;
  for (auto [method, overridden] : virtualOverrideEdges) {
    familyMembers.insert(method);
    familyMembers.insert(overridden);
  }
  for (const auto &edge : callEdges)
    for (Operation *target : edge.second)
      addDependency(edge.first, target);

  // Keep membership inventories alive across edge visits. Reconstructing one
  // from the full destination vector for every visit was quadratic in the
  // size of generic class libraries.
  llvm::DenseMap<Operation *, llvm::StringSet<>> capturedPaths;
  for (const auto &entry : result.descriptors)
    for (const auto &capture : entry.second)
      capturedPaths[entry.first].insert(capture.first);

  // The same paths reach thousands of callers in a class library, so the
  // propagation names each path by a number: an edge visit then hashes an
  // integer instead of the path. Each node's paths are also kept in insertion
  // order, so a dependency edge consumes only the paths added since its
  // previous visit, and the paths a node gains are added to its string set
  // afterwards in the order this loop found them.
  llvm::StringMap<unsigned> pathNumbers;
  SmallVector<StringRef> pathNames;
  struct PathSet {
    llvm::DenseSet<unsigned> members;
    SmallVector<unsigned> ordered;
    size_t initial = 0;
  };
  auto numberPaths =
      [&](const llvm::DenseMap<Operation *, llvm::StringSet<>> &strings,
          llvm::DenseMap<Operation *, PathSet> &numbers) {
        for (const auto &entry : strings) {
          PathSet &paths = numbers[entry.first];
          for (const auto &path : entry.second) {
            auto [found, inserted] =
                pathNumbers.try_emplace(path.getKey(), pathNames.size());
            if (inserted)
              pathNames.push_back(found->getKey());
            paths.members.insert(found->second);
            paths.ordered.push_back(found->second);
          }
          paths.initial = paths.ordered.size();
        }
      };
  llvm::DenseMap<Operation *, PathSet> readPaths;
  numberPaths(result.readDescriptors, readPaths);
  // The reads that reach a unit without passing through a method call, which
  // adds nothing to an implicit sensitivity (IEEE 1800-2023 9.2.2.2.1), and
  // the writes that a unit makes only through a virtual family or interface.
  llvm::DenseMap<Operation *, PathSet> procedureReadPaths;
  numberPaths(procedureReads, procedureReadPaths);
  llvm::DenseMap<Operation *, PathSet> uncertainWrittenPaths;
  llvm::DenseMap<Operation *, PathSet> uncertainWholeWrittenPaths;
  // Of the uncertain writes, those that a virtual family makes.
  llvm::DenseMap<Operation *, PathSet> familyWrittenPaths;
  llvm::DenseMap<Operation *, PathSet> familyVirtualWrittenPaths;
  llvm::DenseMap<Operation *, PathSet> containerReadPaths;
  numberPaths(result.containerReadDescriptors, containerReadPaths);
  llvm::DenseMap<Operation *, PathSet> writtenPaths;
  numberPaths(writtenDescriptors, writtenPaths);
  llvm::DenseMap<Operation *, PathSet> partWrittenPaths;
  numberPaths(result.partWrittenDescriptors, partWrittenPaths);
  llvm::DenseMap<Operation *, PathSet> wholeWrittenPaths;
  numberPaths(result.wholeWrittenDescriptors, wholeWrittenPaths);
  llvm::DenseMap<Operation *, PathSet> nonblockingWrittenPaths;
  numberPaths(result.nonblockingWrittenDescriptors, nonblockingWrittenPaths);
  llvm::DenseMap<Operation *, PathSet> virtualReadPaths;
  numberPaths(result.virtualInterfaceReadMembers, virtualReadPaths);
  llvm::DenseMap<Operation *, PathSet> virtualProcedureReadPaths;
  numberPaths(virtualProcedureReads, virtualProcedureReadPaths);
  llvm::DenseMap<Operation *, PathSet> uncertainVirtualWrittenPaths;
  llvm::DenseMap<Operation *, PathSet> virtualPartWrittenPaths;
  numberPaths(result.virtualInterfacePartWrittenMembers,
              virtualPartWrittenPaths);
  llvm::DenseMap<Operation *, PathSet> virtualWholeWrittenPaths;
  numberPaths(result.virtualInterfaceWholeWrittenMembers,
              virtualWholeWrittenPaths);
  llvm::DenseMap<Operation *, PathSet> virtualNonblockingWrittenPaths;
  numberPaths(result.virtualInterfaceNonblockingWrittenMembers,
              virtualNonblockingWrittenPaths);

  // Populate every node before taking references to DenseMap values in the
  // propagation loop; inserting a previously empty destination there could
  // rehash a map and invalidate the active source vector.
  auto prepareNode = [&](Operation *node) {
    (void)result.descriptors[node];
    (void)result.readDescriptors[node];
    (void)result.containerReadDescriptors[node];
    (void)writtenDescriptors[node];
    (void)result.partWrittenDescriptors[node];
    (void)result.wholeWrittenDescriptors[node];
    (void)result.nonblockingWrittenDescriptors[node];
    (void)result.virtualInterfaceReadMembers[node];
    (void)result.virtualInterfacePartWrittenMembers[node];
    (void)result.virtualInterfaceWholeWrittenMembers[node];
    (void)result.virtualInterfaceNonblockingWrittenMembers[node];
    (void)capturedPaths[node];
    (void)readPaths[node];
    (void)procedureReadPaths[node];
    (void)uncertainWrittenPaths[node];
    (void)virtualProcedureReadPaths[node];
    (void)uncertainWholeWrittenPaths[node];
    (void)uncertainVirtualWrittenPaths[node];
    (void)familyWrittenPaths[node];
    (void)familyVirtualWrittenPaths[node];
    (void)containerReadPaths[node];
    (void)writtenPaths[node];
    (void)partWrittenPaths[node];
    (void)wholeWrittenPaths[node];
    (void)nonblockingWrittenPaths[node];
    (void)virtualReadPaths[node];
    (void)virtualPartWrittenPaths[node];
    (void)virtualWholeWrittenPaths[node];
    (void)virtualNonblockingWrittenPaths[node];
  };
  for (const auto &entry : dependents) {
    prepareNode(entry.first);
    for (const CaptureDependency &dependency : entry.second)
      prepareNode(dependency.destination);
  }

  auto bindObjectWrites = [&](Operation *source, Operation *destination) {
    if (!objectWrites.count(source))
      return false;
    bool changed = false;
    auto sites = objectSites.find({destination, source});
    // In an override the same position denotes the same argument.
    if (sites == objectSites.end()) {
      auto &writes = objectWrites[destination];
      for (unsigned position : objectWrites[source])
        changed |= writes.insert(position);
    } else {
      auto positions = objectWrites.lookup(source);
      for (auto call : sites->second) {
        auto actuals = getChildren(call);
        for (unsigned position : positions) {
          if (!position && !call.getHasThisClass()) {
            changed |= recordObjectWrite(destination, nullptr);
            continue;
          }
          size_t index = position ? position - 1 + call.getHasThisClass() : 0;
          if (index >= actuals.size())
            changed |= result.writesThroughHandle.insert(destination).second;
          else
            changed |= recordObjectWrite(destination, actuals[index]);
        }
      }
    }
    return changed;
  };

  SmallVector<Operation *> worklist;
  llvm::DenseSet<Operation *> queued;
  auto enqueue = [&](Operation *source) {
    if ((dependents.contains(source) || refBindings.contains(source)) &&
        queued.insert(source).second)
      worklist.push_back(source);
  };
  for (const auto &entry : dependents)
    enqueue(entry.first);

  for (const auto &entry : refBindings)
    enqueue(entry.first);
  for (size_t next = 0; next < worklist.size(); ++next) {
    Operation *source = worklist[next];
    queued.erase(source);
    // A recursive call can permute the formals. It has no capture edge
    // to itself, but a new binding still belongs on the same worklist.
    if (hasResolver && objectSites.count({source, source}) &&
        bindObjectWrites(source, source))
      enqueue(source);
    // A ref forwarded by another function remains a write through that
    // function's formal until a call binds it to storage (13.5.2).
    if (auto bindings = refBindings.find(source); bindings != refBindings.end())
      for (auto [formal, caller, actual] : bindings->second) {
        if (!writtenRefs.contains(formal))
          continue;
        if (auto passed =
                dyn_cast_or_null<semantic::SVFormalArgumentSymbolOp>(actual);
            passed &&
            passed.getDirection() == semantic::SVArgumentDirection::Ref &&
            getOwningSubroutine(passed) == caller) {
          if (writtenRefs.insert(passed).second)
            enqueue(caller);
        } else if (recordPublication(caller, actual ? getDebugName(actual)
                                                    : StringRef{})) {
          enqueue(caller);
        }
      }
    if (!dependents.contains(source))
      continue;
    auto &sourceDescriptors = result.descriptors[source];
    auto &sourceReads = readPaths[source];
    auto &sourceContainerReads = containerReadPaths[source];
    auto &sourceWrites = writtenPaths[source];
    auto &sourcePartWrites = partWrittenPaths[source];
    auto &sourceWholeWrites = wholeWrittenPaths[source];
    auto &sourceNonblockingWrites = nonblockingWrittenPaths[source];
    auto &sourceVirtualReads = virtualReadPaths[source];
    auto &sourceVirtualPartWrites = virtualPartWrittenPaths[source];
    auto &sourceVirtualWholeWrites = virtualWholeWrittenPaths[source];
    auto &sourceVirtualNonblockingWrites =
        virtualNonblockingWrittenPaths[source];
    for (CaptureDependency &dependency : dependents[source]) {
      Operation *destination = dependency.destination;
      bool changed = false;
      auto &captures = result.descriptors[destination];
      auto &seen = capturedPaths[destination];
      bool lexicalContinuous = hasLexicalContinuousSensitivity(destination);
      bool destinationContext =
          result.contextStorageSources.contains(destination);
      bool sourceContext = result.contextStorageSources.contains(source);
      for (; dependency.descriptorCursor < sourceDescriptors.size();
           ++dependency.descriptorCursor) {
        const auto &capture = sourceDescriptors[dependency.descriptorCursor];
        // Functions and tasks resolve ordinary design storage from their
        // context. Keeping callee-only storage in the caller made large class
        // libraries grow a quadratic capture ABI even though no reference is
        // passed at the call site.
        if ((destinationContext || (lexicalContinuous && sourceContext)) &&
            isContextResolvableStorage(capture.second))
          continue;
        if (seen.insert(capture.first).second) {
          captures.push_back(capture);
          changed = true;
        }
      }
      auto addPaths = [&](const PathSet &from, PathSet &to, size_t &cursor,
                          StringRef instance = {}) {
        for (; cursor < from.ordered.size(); ++cursor) {
          unsigned path = from.ordered[cursor];
          if (isInstancePath(pathNames[path], instance))
            continue;
          if (to.members.insert(path).second) {
            to.ordered.push_back(path);
            changed = true;
          }
        }
      };
      if (lexicalContinuous) {
        dependency.readCursor = sourceReads.ordered.size();
        dependency.containerReadCursor = sourceContainerReads.ordered.size();
        dependency.virtualReadCursor = sourceVirtualReads.ordered.size();
      } else {
        addPaths(sourceReads, readPaths[destination], dependency.readCursor);
        addPaths(sourceContainerReads, containerReadPaths[destination],
                 dependency.containerReadCursor);
        addPaths(sourceVirtualReads, virtualReadPaths[destination],
                 dependency.virtualReadCursor);
      }
      // A path the source writes in part, whole or with a nonblocking
      // assignment is written so by its callers too.
      addPaths(sourceWrites, writtenPaths[destination],
               dependency.writtenCursor);
      addPaths(sourcePartWrites, partWrittenPaths[destination],
               dependency.partWrittenCursor);
      const bool mayNotRun = familyMembers.contains(source) ||
                             conditionalCalls.contains({destination, source});
      if (mayNotRun || uncertainCalls.contains({destination, source})) {
        addPaths(sourceWrites, uncertainWrittenPaths[destination],
                 dependency.uncertainWrittenByMethodCursor);
        addPaths(sourceWholeWrites, uncertainWholeWrittenPaths[destination],
                 dependency.uncertainWholeWrittenByMethodCursor);
        addPaths(sourceVirtualWholeWrites,
                 uncertainVirtualWrittenPaths[destination],
                 dependency.uncertainVirtualWrittenByMethodCursor);
      } else {
        addPaths(sourceWholeWrites, wholeWrittenPaths[destination],
                 dependency.wholeWrittenCursor);
        addPaths(sourceVirtualWholeWrites,
                 virtualWholeWrittenPaths[destination],
                 dependency.virtualWholeWrittenCursor);
      }
      if (mayNotRun) {
        addPaths(sourceWrites, familyWrittenPaths[destination],
                 dependency.familyWrittenByMethodCursor);
        addPaths(sourceVirtualWholeWrites,
                 familyVirtualWrittenPaths[destination],
                 dependency.familyVirtualWrittenByMethodCursor);
      }
      addPaths(familyWrittenPaths[source], familyWrittenPaths[destination],
               dependency.familyWrittenCursor);
      addPaths(familyVirtualWrittenPaths[source],
               familyVirtualWrittenPaths[destination],
               dependency.familyVirtualWrittenCursor);
      addPaths(uncertainWrittenPaths[source],
               uncertainWrittenPaths[destination],
               dependency.uncertainWrittenCursor);
      addPaths(uncertainWholeWrittenPaths[source],
               uncertainWholeWrittenPaths[destination],
               dependency.uncertainWholeWrittenCursor);
      addPaths(uncertainVirtualWrittenPaths[source],
               uncertainVirtualWrittenPaths[destination],
               dependency.uncertainVirtualWrittenCursor);
      auto method = dyn_cast<semantic::SVSubroutineSymbolOp>(source);
      if ((!method || !isInstanceMethod(method)) &&
          !objectCalls.contains({destination, source})) {
        addPaths(procedureReadPaths[source], procedureReadPaths[destination],
                 dependency.procedureReadCursor,
                 virtualOnly.lookup({destination, source}));
        addPaths(virtualProcedureReadPaths[source],
                 virtualProcedureReadPaths[destination],
                 dependency.virtualProcedureReadCursor);
      }
      addPaths(sourceNonblockingWrites, nonblockingWrittenPaths[destination],
               dependency.nonblockingWrittenCursor);
      addPaths(sourceVirtualPartWrites, virtualPartWrittenPaths[destination],
               dependency.virtualPartWrittenCursor);
      addPaths(sourceVirtualNonblockingWrites,
               virtualNonblockingWrittenPaths[destination],
               dependency.virtualNonblockingWrittenCursor);
      if (hasResolver)
        changed |= bindObjectWrites(source, destination);
      if (result.writesThroughHandle.contains(source) &&
          result.writesThroughHandle.insert(destination).second)
        changed = true;
      if (auto effect = result.mayPublishSchedulerState.find(source);
          effect != result.mayPublishSchedulerState.end())
        changed |= recordPublication(destination, effect->second);
      if (result.mayNotRunInNetDelay.contains(source) &&
          result.mayNotRunInNetDelay.insert(destination).second)
        changed = true;
      if (Operation *subroutine =
              result.disallowedNetDelaySubroutines.lookup(source))
        result.disallowedNetDelaySubroutines.try_emplace(destination,
                                                         subroutine);
      if (result.mayRunForeignCode.contains(source) &&
          result.mayRunForeignCode.insert(destination).second)
        changed = true;
      if (result.passesWritableReference.contains(source) &&
          result.passesWritableReference.insert(destination).second)
        changed = true;
      if (changed)
        enqueue(destination);
    }
  }

  // Each string set gains its new paths in the order the propagation found
  // them, as when the loop inserted them itself.
  for (auto [numbers, strings] :
       {std::pair(&readPaths, &result.readDescriptors),
        std::pair(&containerReadPaths, &result.containerReadDescriptors),
        std::pair(&writtenPaths, &writtenDescriptors),
        std::pair(&partWrittenPaths, &result.partWrittenDescriptors),
        std::pair(&wholeWrittenPaths, &result.wholeWrittenDescriptors),
        std::pair(&nonblockingWrittenPaths,
                  &result.nonblockingWrittenDescriptors),
        std::pair(&virtualReadPaths, &result.virtualInterfaceReadMembers),
        std::pair(&virtualPartWrittenPaths,
                  &result.virtualInterfacePartWrittenMembers),
        std::pair(&virtualWholeWrittenPaths,
                  &result.virtualInterfaceWholeWrittenMembers),
        std::pair(&virtualNonblockingWrittenPaths,
                  &result.virtualInterfaceNonblockingWrittenMembers)})
    for (const auto &[node, paths] : *numbers) {
      llvm::StringSet<> &names = (*strings)[node];
      for (unsigned path : ArrayRef(paths.ordered).drop_front(paths.initial))
        names.insert(pathNames[path]);
    }

  // Keep what only method calls read for the functions an always_comb or
  // always_latch calls (IEEE 1800-2023 9.2.2.2.1).
  llvm::DenseSet<Operation *> implicitProcesses;
  for (const PreparedUnit &unit : analysisUnits.units)
    if (unit.entryKind == sim::EntryKind::AlwaysComb ||
        unit.entryKind == sim::EntryKind::AlwaysLatch)
      implicitProcesses.insert(unit.source);
  for (const auto &[callee, dependencies] : dependents) {
    if (llvm::none_of(dependencies, [&](const CaptureDependency &dependency) {
          return implicitProcesses.contains(dependency.destination);
        }))
      continue;
    // What the functions that it calls read, it reads too.
    llvm::SetVector<Operation *> readers;
    readers.insert(callee);
    for (unsigned index = 0; index < readers.size(); ++index) {
      Operation *reader = readers[index];
      if (auto windows = readWindows.find(reader); windows != readWindows.end())
        for (const auto &read : windows->second)
          llvm::append_range(result.readWindows[callee][read.getKey()],
                             read.second);
      if (auto targets = callEdges.find(reader); targets != callEdges.end())
        for (Operation *target : targets->second)
          if (keepsReadWindows(target) &&
              !objectCalls.contains({reader, target}))
            readers.insert(target);
    }
    for (auto [reads, procedure] :
         {std::pair(&readPaths, &procedureReadPaths),
          std::pair(&virtualReadPaths, &virtualProcedureReadPaths)}) {
      const PathSet &own = (*procedure)[callee];
      for (unsigned path : (*reads)[callee].ordered)
        if (!own.members.contains(path))
          result.methodReads[callee].insert(pathNames[path]);
    }
  }

  // What a unit may write and also reads itself stays an input, like a
  // variable that it writes in part: the process ignores a store that it makes
  // while it runs. It cannot tell its own nonblocking update from another
  // one, so a variable that a call updates so counts as written. For a call
  // of a method that takes every implementation the call may run: one that the
  // object does not have must not hide the changes that others make.
  llvm::EquivalenceClasses<Operation *> families;
  for (auto [method, overridden] : virtualOverrideEdges)
    families.unionSets(method, overridden);
  auto implementations = [&](Operation *member) {
    SmallVector<Operation *> methods;
    for (Operation *method : families.members(member))
      if (auto declaration = dyn_cast<semantic::SVSubroutineSymbolOp>(method);
          !declaration || !declaration.getIsPure().value_or(false))
        methods.push_back(method);
    return methods;
  };
  auto getCallees = [&](Operation *caller, Operation *target) {
    return familyMembers.contains(target) &&
                   !superCalls.contains({caller, target})
               ? implementations(target)
               : SmallVector<Operation *>{target};
  };
  // Follow the calls from the exported subroutines and from all other code to
  // find what only a call from C can run (IEEE 1800-2023 35.7).
  auto addWithCallees = [&](Operation *source,
                            llvm::DenseSet<Operation *> &reached) {
    SmallVector<Operation *> pending{source};
    while (!pending.empty()) {
      Operation *caller = pending.pop_back_val();
      if (!reached.insert(caller).second)
        continue;
      if (auto targets = callEdges.find(caller); targets != callEdges.end())
        for (Operation *target : targets->second)
          llvm::append_range(pending, getCallees(caller, target));
    }
  };
  llvm::DenseSet<Operation *> exported, calledByHDL;
  for (const PreparedUnit &unit : analysisUnits.units)
    if (auto subroutine = dyn_cast<semantic::SVSubroutineSymbolOp>(unit.source);
        subroutine && subroutine.getDpiExportCIdentifierAttr())
      addWithCallees(subroutine, exported);
  if (!exported.empty())
    for (const auto &[caller, targets] : callEdges)
      if (!exported.contains(caller))
        for (Operation *target : targets)
          for (Operation *callee : getCallees(caller, target))
            addWithCallees(callee, calledByHDL);
  for (Operation *source : exported)
    if (!calledByHDL.contains(source))
      result.exportOnlyCode.insert(source);
  // The operands of an event expression or a condition are what its evaluation
  // reads (IEEE 1800-2023 9.4.2), not what the processes read that it starts
  // with fork ... join_none, assign or force in a function (4.9.2). Remove
  // what only these read.
  llvm::SetVector<Operation *> observing;
  for (const PreparedUnit &unit : analysisUnits.units)
    if (unit.entryKind == sim::EntryKind::Observer &&
        (!forkingUnits.empty() || overrides.contains(unit.source)))
      observing.insert(unit.source);
  const size_t observerCount = observing.size();
  for (size_t index = 0; index != observerCount; ++index) {
    Operation *observer = observing[index];
    if (!forkingUnits.empty())
      if (auto targets = callEdges.find(observer); targets != callEdges.end())
        for (Operation *target : targets->second)
          observing.insert_range(getCallees(observer, target));
  }
  for (auto [position, unit] : llvm::enumerate(observing)) {
    llvm::SetVector<Operation *> evaluated, started;
    bool forks = false;
    auto follow = [&](llvm::SetVector<Operation *> &reached, auto &&onlyForks) {
      for (unsigned index = 0; index < reached.size(); ++index) {
        Operation *caller = reached[index];
        auto targets = callEdges.find(caller);
        forks |= forkingUnits.contains(caller);
        if (targets == callEdges.end())
          continue;
        for (Operation *target : targets->second)
          (onlyForks(caller, target) ? started : reached)
              .insert_range(getCallees(caller, target));
      }
    };
    evaluated.insert(unit);
    follow(evaluated, [&](Operation *caller, Operation *target) {
      auto uses = forkedUses.find(caller);
      return uses != forkedUses.end() && uses->second.onlyForks(target);
    });
    if (overrides.contains(unit)) {
      // Follow only calls made by this evaluation. The other assignments
      // and fork children have independent sensitivity (4.9.2, 10.6).
      Builder builder(unit->getContext());
      llvm::SetVector<Attribute> members;
      for (Operation *reader : evaluated) {
        if (auto found = readWindows.find(reader); found != readWindows.end())
          for (const auto &read : found->second)
            llvm::append_range(result.readWindows[unit][read.getKey()],
                               read.second);
        if (auto found = virtualReceivers.find(reader);
            found != virtualReceivers.end())
          for (auto &[receiver, key] : found->second) {
            llvm::SetVector<Operation *> receivers;
            receivers.insert(receiver);
            for (unsigned i = 0; i < receivers.size(); ++i) {
              Operation *base = receivers[i];
              uint64_t low = 0, width = 0;
              while (auto window = getStaticSelectWindow(base)) {
                low += window->first;
                if (!width)
                  width = window->second;
                base = getChildren(base).front();
              }
              SmallVector<Attribute> indices;
              if (isa<semantic::SVElementSelectExpressionOp>(base)) {
                auto parts = getChildren(base);
                auto index = getBindingReference(parts[1]);
                if (!index)
                  continue;
                auto type = parts[1]->getAttrOfType<TypeAttr>("semantic_type");
                indices.push_back(builder.getStringAttr(index->path));
                indices.push_back(builder.getBoolAttr(
                    type && isSignedSemanticType(type.getValue())));
                base = parts.front();
              }
              auto name = getBindingReference(base);
              if (!name)
                continue;
              for (auto *caller : evaluated)
                if (auto actuals = interfaceActuals.find(caller);
                    actuals != interfaceActuals.end())
                  for (auto [formal, actual] : actuals->second)
                    if (name->path == formal)
                      receivers.insert(actual);
              members.insert(builder.getArrayAttr(
                  {builder.getStringAttr(name->path),
                   builder.getStringAttr(key), builder.getI64IntegerAttr(low),
                   builder.getI64IntegerAttr(width),
                   builder.getArrayAttr(indices)}));
            }
          }
      }
      if (!members.empty())
        sim::set<sim::metadata::CalleeVirtualInterfaceReads>(
            unit->getParentOp(), builder.getArrayAttr(members.getArrayRef()));
    }
    if (!forks)
      continue;
    follow(started, [](Operation *, Operation *) { return false; });
    auto removeForkedReads = [&](llvm::DenseMap<Operation *, PathSet> &paths,
                                 llvm::StringSet<> ForkedUses::*forked,
                                 llvm::StringSet<> ForkedUses::*own,
                                 llvm::StringSet<> &reads) {
      llvm::StringSet<> ownReads, forkedReads;
      auto addDirectReads = [&](Operation *source, llvm::StringSet<> &to) {
        if (auto direct = paths.find(source); direct != paths.end())
          for (unsigned path : ArrayRef(direct->second.ordered)
                                   .take_front(direct->second.initial))
            to.insert(pathNames[path]);
      };
      for (Operation *source : started)
        addDirectReads(source, forkedReads);
      for (Operation *source : evaluated) {
        auto uses = forkedUses.find(source);
        if (uses == forkedUses.end()) {
          addDirectReads(source, ownReads);
          continue;
        }
        for (const auto &path : uses->second.*forked)
          forkedReads.insert(path.getKey());
        for (const auto &path : uses->second.*own)
          ownReads.insert(path.getKey());
      }
      for (const auto &path : forkedReads)
        if (!ownReads.contains(path.getKey()))
          reads.erase(path.getKey());
    };
    // The observer watches the members that the functions it calls read
    // through a virtual interface, in every instance.
    removeForkedReads(virtualReadPaths, &ForkedUses::forkedMembers,
                      &ForkedUses::ownMembers,
                      result.virtualInterfaceReadMembers[unit]);
    // It also watches the contents of the containers that they read.
    removeForkedReads(containerReadPaths, &ForkedUses::forkedContainers,
                      &ForkedUses::ownContainers,
                      result.containerReadDescriptors[unit]);
    if (position < observerCount)
      removeForkedReads(readPaths, &ForkedUses::forkedReads,
                        &ForkedUses::ownReads, result.readDescriptors[unit]);
  }
  // Only the implicit sensitivity of always_comb and always_latch uses this.
  llvm::SetVector<Operation *> implicitlySensitive;
  for (const PreparedUnit &unit : analysisUnits.units)
    if (unit.entryKind == sim::EntryKind::AlwaysComb ||
        unit.entryKind == sim::EntryKind::AlwaysLatch)
      implicitlySensitive.insert(unit.source);
  for (unsigned index = 0; index < implicitlySensitive.size(); ++index) {
    Operation *caller = implicitlySensitive[index];
    if (auto targets = callEdges.find(caller); targets != callEdges.end())
      for (Operation *target : targets->second) {
        implicitlySensitive.insert(target);
        for (Operation *method : getCallees(caller, target))
          implicitlySensitive.insert(method);
      }
  }
  // The paths that each of these units writes whole, whatever implementation
  // of a method runs in it.
  using PathMap = llvm::DenseMap<Operation *, PathSet>;
  auto contains = [](const PathMap &paths, Operation *node, unsigned path) {
    auto found = paths.find(node);
    return found != paths.end() && found->second.members.contains(path);
  };
  auto getAlwaysWritten = [&](const PathMap &certain, const PathMap &uncertain,
                              const PathMap &nonblocking) {
    llvm::DenseMap<Operation *, llvm::DenseSet<unsigned>> always;
    llvm::DenseSet<unsigned> wanted;
    for (Operation *node : implicitlySensitive)
      if (auto found = uncertain.find(node); found != uncertain.end())
        wanted.insert(found->second.members.begin(),
                      found->second.members.end());
    if (wanted.empty())
      return always;
    for (Operation *node : implicitlySensitive)
      if (auto found = certain.find(node); found != certain.end())
        for (unsigned path : found->second.ordered)
          if (wanted.contains(path))
            always[node].insert(path);
    for (bool changed = true; changed;) {
      changed = false;
      for (Operation *caller : llvm::reverse(implicitlySensitive)) {
        if (auto calls = randomizeHooks.find(caller);
            calls != randomizeHooks.end())
          for (ArrayRef<SmallVector<Operation *>> classes : calls->second) {
            llvm::DenseSet<unsigned> written;
            for (Operation *hook : classes.front())
              if (auto found = always.find(hook); found != always.end())
                written.insert(found->second.begin(), found->second.end());
            for (unsigned path : written)
              if (llvm::all_of(
                      classes.drop_front(), [&](ArrayRef<Operation *> hooks) {
                        return llvm::any_of(hooks, [&](Operation *hook) {
                          auto found = always.find(hook);
                          return found != always.end() &&
                                 found->second.contains(path);
                        });
                      }))
                changed |= always[caller].insert(path).second;
          }
        auto targets = callEdges.find(caller);
        if (targets == callEdges.end())
          continue;
        for (Operation *target : targets->second) {
          if (conditionalCalls.contains({caller, target}))
            continue;
          SmallVector<Operation *> methods = getCallees(caller, target);
          if (methods.empty())
            continue;
          const llvm::DenseSet<unsigned> written =
              always.lookup(methods.front());
          // Which instance a virtual interface selects matters for a blocking
          // write, which leaves the variable watched.
          bool selected = uncertainCalls.contains({caller, target});
          for (unsigned path : written)
            if ((!selected || contains(nonblocking, target, path)) &&
                llvm::all_of(ArrayRef(methods).drop_front(),
                             [&](Operation *method) {
                               auto found = always.find(method);
                               return found != always.end() &&
                                      found->second.contains(path);
                             }))
              changed |= always[caller].insert(path).second;
        }
      }
    }
    return always;
  };
  auto alwaysWritten = getAlwaysWritten(
      wholeWrittenPaths, uncertainWrittenPaths, nonblockingWrittenPaths);
  auto alwaysVirtualWritten =
      getAlwaysWritten(virtualWholeWrittenPaths, uncertainVirtualWrittenPaths,
                       virtualNonblockingWrittenPaths);
  // Whether a call of `node` writes `path` whole whatever implementation runs.
  auto everyCallWrites =
      [&](Operation *node, unsigned path,
          const llvm::DenseMap<Operation *, llvm::DenseSet<unsigned>> &always) {
        auto writes = [&](Operation *method) {
          auto found = always.find(method);
          return found != always.end() && found->second.contains(path);
        };
        return familyMembers.contains(node)
                   ? llvm::all_of(implementations(node), writes)
                   : writes(node);
      };
  auto isClassMethod = [&](Operation *node) {
    // The class itself stands for its implicit constructor (8.7).
    auto method = dyn_cast<semantic::SVSubroutineSymbolOp>(node);
    return isa<semantic::SVClassTypeOp>(node) ||
           (method && isInstanceMethod(method));
  };
  for (Operation *node : implicitlySensitive) {
    auto found = uncertainWrittenPaths.find(node);
    if (found == uncertainWrittenPaths.end())
      continue;
    const PathSet &certain = wholeWrittenPaths[node];
    const PathSet &family = familyWrittenPaths[node];
    const PathSet &whole = uncertainWholeWrittenPaths[node];
    const PathSet &reads = procedureReadPaths[node];
    auto &wholeWritten = result.wholeWrittenDescriptors[node];
    for (unsigned path : found->second.ordered) {
      bool nonblocking = contains(nonblockingWrittenPaths, node, path);
      if (everyCallWrites(node, path, alwaysWritten) ||
          (nonblocking && !isClassMethod(node) && whole.members.contains(path)))
        wholeWritten.insert(pathNames[path]);
      else if (certain.members.contains(path) && familyMembers.contains(node))
        wholeWritten.erase(pathNames[path]);
      else if (!nonblocking && !certain.members.contains(path) &&
               family.members.contains(path) && reads.members.contains(path))
        result.partWrittenDescriptors[node].insert(pathNames[path]);
    }
  }
  for (Operation *node : implicitlySensitive) {
    auto found = uncertainVirtualWrittenPaths.find(node);
    if (found == uncertainVirtualWrittenPaths.end())
      continue;
    const PathSet &certain = virtualWholeWrittenPaths[node];
    const PathSet &family = familyVirtualWrittenPaths[node];
    const PathSet &reads = virtualProcedureReadPaths[node];
    auto &wholeWritten = result.virtualInterfaceWholeWrittenMembers[node];
    for (unsigned path : found->second.ordered) {
      bool nonblocking = contains(virtualNonblockingWrittenPaths, node, path);
      if (everyCallWrites(node, path, alwaysVirtualWritten) ||
          (nonblocking && !isClassMethod(node))) {
        wholeWritten.insert(pathNames[path]);
        continue;
      }
      if (certain.members.contains(path)) {
        if (!familyMembers.contains(node))
          continue;
        wholeWritten.erase(pathNames[path]);
      }
      auto &kind = !nonblocking && family.members.contains(path) &&
                           reads.members.contains(path)
                       ? result.virtualInterfacePartWrittenMembers
                       : result.virtualInterfaceMethodWrittenMembers;
      kind[node].insert(pathNames[path]);
    }
  }

  // IEEE 1800-2023 9.2.2.2.1(b) excludes from the implicit sensitivity of an
  // always_comb procedure what it writes, including in called functions;
  // always_latch follows the same rules (9.2.2.3). Direct writes are also
  // observed during lowering, but the transitive callee contract must be
  // filtered here before it is frozen onto call sites; otherwise a
  // read-modify-write helper makes the process wake on its own output forever
  // in the same time slot. A variable written only in part stays read: its
  // other parts are still inputs (11.5.3). The process watches it and ignores
  // the stores it makes itself.
  for (const PreparedUnit &unit : analysisUnits.units) {
    if (unit.entryKind != sim::EntryKind::AlwaysComb &&
        unit.entryKind != sim::EntryKind::AlwaysLatch)
      continue;
    // An update that a call may not make does not hide the changes of others.
    llvm::StringSet<> uncertainUpdates;
    if (auto uncertain = uncertainWrittenPaths.find(unit.source);
        uncertain != uncertainWrittenPaths.end())
      for (unsigned path : uncertain->second.ordered) {
        if (!contains(nonblockingWrittenPaths, unit.source, path) ||
            contains(wholeWrittenPaths, unit.source, path))
          continue;
        if (auto always = alwaysWritten.find(unit.source);
            always != alwaysWritten.end() && always->second.contains(path))
          continue;
        auto countsAsWritten = [&](Operation *target) {
          return !conditionalCalls.contains({unit.source, target}) &&
                 result.wholeWrittenDescriptors[target].contains(
                     pathNames[path]);
        };
        if (llvm::none_of(callEdges[unit.source], countsAsWritten))
          uncertainUpdates.insert(pathNames[path]);
      }
    for (const auto &written : writtenDescriptors[unit.source])
      if (!result.partWrittenDescriptors[unit.source].contains(
              written.getKey()) &&
          !uncertainUpdates.contains(written.getKey()))
        result.readDescriptors[unit.source].erase(written.getKey());
  }

  // Non-callable code units still need the complete transitive read set for
  // implicit sensitivity and observer dependencies. Reattach those descriptor
  // records only at the process boundary; callable units keep their compact,
  // direct context bindings.
  for (const PreparedUnit &unit : analysisUnits.units) {
    if (result.contextStorageSources.contains(unit.source))
      continue;
    auto &captures = result.descriptors[unit.source];
    llvm::StringSet<> seen;
    for (const auto &capture : captures)
      seen.insert(capture.first);
    // A handle may select the variable that a called subroutine writes by
    // another name, and what it writes is no input then either (9.2.2.2.1(b)).
    if (auto members = result.virtualInterfaceReadMembers.find(unit.source);
        members != result.virtualInterfaceReadMembers.end() &&
        implicitlySensitive.contains(unit.source))
      for (const auto &written : writtenDescriptors[unit.source]) {
        StringRef path = written.getKey();
        auto descriptor = descriptors.find(path);
        if (descriptor != descriptors.end() &&
            descriptor->second.kind == DescriptorInfo::Kind::Storage &&
            llvm::any_of(members->second,
                         [&](const auto &member) {
                           StringRef name = member.getKey().split('\n').second;
                           StringRef scope = path;
                           return scope.consume_back(name) &&
                                  scope.ends_with(".");
                         }) &&
            seen.insert(path).second)
          captures.push_back({path.str(), descriptor->second});
      }
    for (const auto &read : result.readDescriptors[unit.source]) {
      auto descriptor = descriptors.find(read.getKey());
      if (descriptor != descriptors.end() && seen.insert(read.getKey()).second)
        captures.push_back({read.getKey().str(), descriptor->second});
    }
  }

  // An observer gets handles of all that its expression reads from the unit
  // that contains it, also of what only a called function names (IEEE 1800-2023
  // 9.4.2, 10.6). A subroutine binds that storage from its context. A process
  // is not sensitive to what only the history of an expression reads (16.9.3),
  // but it starts the sampler of the history.
  for (const PreparedUnit &unit : analysisUnits.units) {
    if (unit.entryKind != sim::EntryKind::Observer)
      continue;
    Operation *owner = unit.source->getParentOp();
    while (owner && !entryKinds.contains(owner))
      owner = owner->getParentOp();
    if (!owner || (!result.contextStorageSources.contains(owner) &&
                   !sim::has<sim::metadata::SampledObserver>(unit.source)))
      continue;
    auto observed = result.descriptors.find(unit.source);
    if (observed == result.descriptors.end())
      continue;
    SmallVector<std::pair<std::string, DescriptorInfo>> missing;
    llvm::StringSet<> bound;
    for (const auto &capture : result.descriptors[owner])
      bound.insert(capture.first);
    const bool subroutine = result.contextStorageSources.contains(owner);
    for (const auto &capture : observed->second)
      if ((!subroutine || isContextResolvableStorage(capture.second)) &&
          bound.insert(capture.first).second)
        missing.push_back(capture);
    llvm::append_range(result.descriptors[owner], missing);
  }

  for (auto &entry : result.descriptors)
    llvm::sort(entry.second, [](const auto &lhs, const auto &rhs) {
      if (lhs.second.kind != rhs.second.kind)
        return lhs.second.kind < rhs.second.kind;
      if (lhs.second.id != rhs.second.id)
        return lhs.second.id < rhs.second.id;
      return lhs.first < rhs.first;
    });
  for (const PreparedUnit &unit : analysisUnits.units) {
    llvm::sort(
        result.locals[unit.source],
        [](const auto &lhs, const auto &rhs) { return lhs.path < rhs.path; });
    llvm::sort(
        result.constants[unit.source],
        [](const auto &lhs, const auto &rhs) { return lhs.path < rhs.path; });
    llvm::sort(
        result.observerLocals[unit.source],
        [](const auto &lhs, const auto &rhs) { return lhs.path < rhs.path; });
    llvm::sort(
        result.observerValues[unit.source],
        [](const auto &lhs, const auto &rhs) { return lhs.path < rhs.path; });
  }
  // An observer reaches a ref formal the way its subroutine's body does (see
  // PrepareCodeUnits): through a plain reference only in a direct task that
  // is no instance class method and has no indirect actual, and through an
  // argument reference otherwise.
  for (auto &entry : result.observerLocals)
    for (PreparedLocal &local : entry.second) {
      auto formal =
          dyn_cast_or_null<semantic::SVFormalArgumentSymbolOp>(local.source);
      if (!formal || local.argumentRef ||
          formal.getDirection() != semantic::SVArgumentDirection::Ref)
        continue;
      auto subroutine =
          formal->getParentOfType<semantic::SVSubroutineSymbolOp>();
      if (!subroutine)
        continue;
      bool directTask = !subroutine.getIsDpiImport().value_or(false) &&
                        subroutine.getSubroutineKind() ==
                            semantic::SVSubroutineKind::Task;
      bool instanceClassMethod = getOwningClass(subroutine) &&
                                 !subroutine.getIsStatic().value_or(false);
      local.argumentRef = !directTask || instanceClassMethod ||
                          result.indirectRefTasks.contains(subroutine);
    }
  return result;
}

} // namespace talos::simlowering
