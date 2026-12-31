//===- PrepareRandomization.cpp - Randomization contracts -----------------===//
//
// Freezes the class randomization facts that unit lowering needs while the
// semantic class and constraint declarations still exist: rand_mode and
// constraint_mode calls, object RNG dispatch, effective constraint sets, and
// the enclosing `this` of unqualified class builtins.
//
//===----------------------------------------------------------------------===//

#include "PrepareDesign.h"

#include "Detail.h"
#include "PrepareCaptures.h"
#include "PrepareDeclarations.h"
#include "PrepareRandomFunctions.h"
#include "PrepareRandomIteration.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Simulation/SimulationVPI.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/ADT/StringSwitch.h"
#include "llvm/ADT/TypeSwitch.h"

#include <functional>
#include <optional>
#include <tuple>

using namespace mlir;

namespace talos::simlowering {

// Each instance elaborates its own classes. Keep each concrete receiver
// inside its branch and select between the results (25.9).
LogicalResult DesignPreparation::bindInterfaceObjectCalls(
    SmallVectorImpl<semantic::SVCallExpressionOp> &calls) {
  bool changed = false;
  SmallVector<semantic::SVInstanceBodySymbolOp> instances;
  SmallVector<Operation *> accesses;
  auto property = [&](Operation *op) {
    auto ref = op->getAttrOfType<SymbolRefAttr>("referenced_symbol");
    return ref && isa_and_nonnull<semantic::SVClassPropertySymbolOp>(
                      semanticSymbols.lookup(ref.getLeafReference()));
  };
  semanticRoot->walk([&](Operation *op) {
    if (auto body = dyn_cast<semantic::SVInstanceBodySymbolOp>(op)) {
      if (body->hasAttr("virtual_interface_identity") &&
          !isCompileTimeOnlyInstanceMember(body))
        instances.push_back(body);
      return;
    }
    if (auto call = dyn_cast<semantic::SVCallExpressionOp>(op)) {
      if (!call.getHasThisClass() || call.getIsSystemCall())
        return;
      accesses.push_back(op);
    } else if (isa<semantic::SVMemberAccessExpressionOp>(op) &&
               op->getParentOfType<semantic::SVConstraintListOp>()) {
      // Keep the receiver and its method together. Selecting a handle
      // first would join unrelated instance-local class types (25.9).
      Operation *parent = op->getParentOp();
      if (auto method = dyn_cast<semantic::SVCallExpressionOp>(parent);
          method && method.getHasThisClass() && getFirstChild(parent) == op)
        return;
      if (property(op) && !property(parent))
        accesses.push_back(op);
      else if (isa<semantic::SVBinaryExpressionOp>(parent) &&
               llvm::any_of(getChildren(parent),
                            llvm::IsaPred<semantic::SVNullLiteralOp>))
        accesses.push_back(op);
    }
  });
  auto elementType = [](Type type) {
    return llvm::TypeSwitch<Type, Type>(type)
        .Case<semantic::RangedUnpackedArrayType, semantic::UnpackedArrayType,
              semantic::DynArrayType, semantic::QueueType,
              semantic::AssocArrayType>(
            [](auto array) { return array.getElementType(); })
        .Default(Type{});
  };
  auto selectedClass = [&](Type type) {
    while (Type element = elementType(type))
      type = element;
    return dyn_cast<semantic::ClassHandleType>(type);
  };
  for (Operation *access : accesses) {
    auto call = dyn_cast<semantic::SVCallExpressionOp>(access);
    Operation *member = call ? getFirstChild(access) : access;
    SmallVector<Operation *> steps;
    while (isa_and_nonnull<semantic::SVElementSelectExpressionOp>(member) ||
           (isa_and_nonnull<semantic::SVMemberAccessExpressionOp>(member) &&
            property(member))) {
      steps.push_back(member);
      member = getFirstChild(member);
    }
    if (!isa_and_nonnull<semantic::SVMemberAccessExpressionOp>(member))
      continue;
    Operation *base = getFirstChild(member);
    auto type =
        base ? base->getAttrOfType<TypeAttr>("semantic_type") : TypeAttr{};
    auto interface =
        type ? dyn_cast<semantic::VirtualInterfaceType>(type.getValue())
             : semantic::VirtualInterfaceType{};
    if (!interface)
      continue;
    auto declared = member->getAttrOfType<TypeAttr>("semantic_type");
    auto handle = declared ? selectedClass(declared.getValue())
                           : semantic::ClassHandleType{};
    Operation *owner =
        handle
            ? semanticSymbols.lookup(handle.getClassName().getLeafReference())
            : nullptr;
    if (!owner || !isCompileTimeOnlyInstanceMember(owner->getParentOp()))
      continue;
    // The port has its own name space (25.5.4). Use its connection in
    // each concrete instance, including any subscript in the modport.
    auto port = member->getAttrOfType<StringAttr>(modportPortNameAttrName);
    auto name = port ? port : member->getAttrOfType<StringAttr>("member_name");
    struct Target {
      Operation *instance;
      Operation *storage;
      SmallVector<Operation *> fields;
      Operation *method = nullptr;
    };
    SmallVector<Target> targets;
    for (auto body : instances) {
      if (body->getAttr("virtual_interface_identity") !=
          interface.getInterfaceName())
        continue;
      Operation *scope = body;
      if (port) {
        auto members = getChildren(body);
        auto it = llvm::find_if(members, [&](Operation *op) {
          return isa<semantic::SVModportSymbolOp>(op) &&
                 op->getAttr("name") == interface.getModport();
        });
        if (it == members.end())
          continue;
        scope = *it;
      }
      for (Operation *field : getChildren(scope)) {
        if (field->getAttr("name") != name)
          continue;
        if (port) {
          if (!isa<semantic::SVModportPortSymbolOp>(field))
            continue;
          field = getFirstChild(field);
          if (!field)
            continue;
        } else if (!isa<semantic::SVVariableSymbolOp>(field))
          continue;
        auto attr = field->getAttrOfType<TypeAttr>("semantic_type");
        auto actual =
            attr ? selectedClass(attr.getValue()) : semantic::ClassHandleType{};
        auto cls = actual ? semanticClasses.lookup(
                                actual.getClassName().getLeafReference())
                          : semantic::SVClassTypeOp{};
        if (!cls)
          continue;
        Target target{body->getParentOp(), field, {}};
        // Follow the same declaration in the concrete hierarchy. A
        // derived declaration may hide a field of a base class.
        for (Operation *step : llvm::reverse(steps)) {
          if (isa<semantic::SVElementSelectExpressionOp>(step)) {
            target.fields.push_back(step);
            continue;
          }
          SmallVector<semantic::SVClassTypeOp> hierarchy;
          if (!cls || failed(collectClassHierarchy(
                          cls, hierarchy, "virtual interface class field")))
            return failure();
          auto symbol = step->getAttrOfType<SymbolRefAttr>("referenced_symbol");
          Operation *decl = semanticSymbols.lookup(symbol.getLeafReference());
          auto proto = cast<semantic::SVClassTypeOp>(decl->getParentOp());
          auto receiver =
              getFirstChild(step)->getAttrOfType<TypeAttr>("semantic_type");
          auto handle = cast<semantic::ClassHandleType>(receiver.getValue());
          auto prototype =
              semanticClasses.lookup(handle.getClassName().getLeafReference());
          SmallVector<semantic::SVClassTypeOp> parents;
          if (!prototype ||
              failed(collectClassHierarchy(prototype, parents,
                                           "virtual interface class field")))
            return failure();
          auto owner = llvm::find(parents, proto);
          if (owner == parents.end() || hierarchy.size() != parents.size())
            return emitError(getSemanticLocation(step))
                   << "class hierarchy in interface instance does not match "
                      "virtual interface";
          auto fields = [](Operation *type) {
            SmallVector<Operation *> result;
            for (auto *child : getChildren(type))
              if (isa<semantic::SVClassPropertySymbolOp>(child))
                result.push_back(child);
            return result;
          };
          auto original = fields(proto);
          auto concrete = fields(hierarchy[owner - parents.begin()]);
          auto ordinal = llvm::find(original, decl) - original.begin();
          if (size_t(ordinal) >= concrete.size() ||
              concrete[ordinal]->getAttr("name") != decl->getAttr("name"))
            return emitError(getSemanticLocation(step))
                   << "class property in interface instance does not match "
                      "virtual interface";
          Operation *resolved = concrete[ordinal];
          target.fields.push_back(resolved);
          auto next = selectedClass(
              resolved->getAttrOfType<TypeAttr>("semantic_type").getValue());
          cls = next ? semanticClasses.lookup(
                           next.getClassName().getLeafReference())
                     : semantic::SVClassTypeOp{};
        }
        if (call) {
          SmallVector<semantic::SVClassTypeOp> hierarchy;
          if (!cls || failed(collectClassHierarchy(
                          cls, hierarchy, "virtual interface class method")))
            return failure();
          for (auto type : llvm::reverse(hierarchy)) {
            for (Operation *child : getChildren(type))
              if (auto candidate = getClassMethod(child);
                  candidate && candidate.getName() == call.getCalleeName()) {
                target.method = candidate;
                break;
              }
            if (target.method)
              break;
          }
          if (!target.method)
            return emitError(getSemanticLocation(call))
                   << "virtual interface class has no method "
                   << call.getCalleeName();
        }
        targets.push_back(std::move(target));
      }
    }
    if (targets.empty())
      return emitError(getSemanticLocation(access))
             << "no interface instance matches this virtual interface class "
                "access";
    // Only a result with the same type in every instance can leave the
    // dispatch. In particular, a method can return a string, but a handle
    // to its instance-local class cannot escape (25.9).
    if (call && !call->getParentOfType<semantic::SVExpressionConstraintOp>() &&
        !isa<semantic::VoidType>(call.getSemanticType()) &&
        llvm::any_of(targets, [&](const Target &target) {
          auto method = cast<semantic::SVSubroutineSymbolOp>(target.method);
          auto signature = dyn_cast_or_null<semantic::SubroutineType>(
              method.getSemanticType().value_or(Type{}));
          auto fn = signature ? dyn_cast<FunctionType>(signature.getSignature())
                              : FunctionType{};
          return !fn || fn.getNumResults() != 1 ||
                 fn.getResult(0) != call.getSemanticType();
        }))
      continue;
    // Interface instances have distinct class types (25.9). Compare a
    // handle with null in its own instance and select between the bits.
    Operation *replace = access;
    if (auto comparison =
            dyn_cast<semantic::SVBinaryExpressionOp>(access->getParentOp())) {
      auto operands = getChildren(comparison);
      if (operands.size() == 2 &&
          isa<semantic::SVNullLiteralOp>(
              operands.front() == access ? operands.back() : operands.front()))
        replace = comparison;
    }
    auto make = [&](StringRef kind, TypeAttr result, ArrayRef<Operation *> args,
                    Operation *symbol = nullptr) {
      OperationState state(getSemanticLocation(access), kind);
      state.addAttribute("node_id", access->getAttr("node_id"));
      state.addAttribute("semantic_type", result);
      state.addAttribute("is_signed", builder.getBoolAttr(isSignedSemanticType(
                                          result.getValue())));
      if (symbol) {
        state.addAttribute(
            "referenced_symbol",
            FlatSymbolRefAttr::get(SymbolTable::getSymbolName(symbol)));
        state.addAttribute("referenced_path",
                           builder.getStringAttr(getHierarchyName(symbol)));
      }
      auto &body = state.addRegion()->emplaceBlock();
      for (auto *arg : args)
        body.push_back(arg);
      return Operation::create(state);
    };
    auto bit =
        semantic::IntegralType::get(builder.getContext(), 1, false, false, 0, 0,
                                    semantic::SVIntegralFlavor::Bit);
    auto select = [&](Operation *test, Operation *yes, Operation *no) {
      auto resultType = yes->getAttrOfType<TypeAttr>("semantic_type");
      // A void call has only the completion bit returned by lowerCall.
      if (isa<semantic::VoidType>(resultType.getValue()))
        resultType = TypeAttr::get(bit);
      auto *result =
          make(semantic::SVConditionalExpressionOp::getOperationName(),
               resultType, {test, yes, no});
      result->setAttr("condition_count", builder.getI64IntegerAttr(1));
      result->setAttr("condition_pattern_flags",
                      builder.getDenseI64ArrayAttr({0}));
      return result;
    };
    Operation *result = nullptr;
    for (const Target &target : llvm::reverse(targets)) {
      Operation *instance =
          make(semantic::SVArbitrarySymbolExpressionOp::getOperationName(),
               type, {}, target.instance);
      Operation *test = make(semantic::SVBinaryExpressionOp::getOperationName(),
                             TypeAttr::get(bit), {base->clone(), instance});
      test->setAttr("operator_kind", semantic::SVBinaryOperatorAttr::get(
                                         builder.getContext(),
                                         semantic::SVBinaryOperator::Equality));
      auto actual = target.storage->getAttrOfType<TypeAttr>("semantic_type");
      Operation *receiver =
          port ? target.storage->clone()
               : make(semantic::SVHierarchicalValueExpressionOp::
                          getOperationName(),
                      actual, {}, target.storage);
      // Keep subscripts inside the selected branch. The null guard goes
      // on the first class handle, after any subscripts of the array.
      bool guard = !result;
      auto guardReceiver = [&] {
        if (!guard ||
            !isa<semantic::ClassHandleType>(
                receiver->getAttrOfType<TypeAttr>("semantic_type").getValue()))
          return;
        auto *null = make(
            semantic::SVNullLiteralOp::getOperationName(),
            TypeAttr::get(semantic::NullType::get(builder.getContext())), {});
        sim::mark<sim::metadata::RandomEvaluationError>(null);
        receiver = select(test, receiver, null);
        guard = false;
      };
      guardReceiver();
      for (auto *field : target.fields) {
        if (isa<semantic::SVElementSelectExpressionOp>(field)) {
          Type array =
              receiver->getAttrOfType<TypeAttr>("semantic_type").getValue();
          Type element = elementType(array);
          if (!element)
            return emitError(getSemanticLocation(field))
                   << "interface instance has a different array type";
          Operation *index = getChildren(field).back()->clone();
          receiver =
              make(semantic::SVElementSelectExpressionOp::getOperationName(),
                   TypeAttr::get(element), {receiver, index});
          guardReceiver();
          continue;
        }
        receiver = make(
            semantic::SVMemberAccessExpressionOp::getOperationName(),
            field->getAttrOfType<TypeAttr>("semantic_type"), {receiver}, field);
        receiver->setAttr("member_name", field->getAttr("name"));
      }
      if (call) {
        Operation *invoke = call->clone();
        invoke->setAttr(
            "referenced_symbol",
            FlatSymbolRefAttr::get(SymbolTable::getSymbolName(target.method)));
        invoke->setAttr("referenced_path",
                        builder.getStringAttr(getHierarchyName(target.method)));
        getFirstChild(invoke)->erase();
        invoke->getRegion(0).front().push_front(receiver);
        receiver = invoke;
      }
      if (replace != access) {
        Operation *compare = replace->clone();
        auto operands = getChildren(compare);
        Operation *original = isa<semantic::SVNullLiteralOp>(operands.front())
                                  ? operands.back()
                                  : operands.front();
        original->getBlock()->getOperations().insert(original->getIterator(),
                                                     receiver);
        original->erase();
        receiver = compare;
      }
      result = result ? select(test, receiver, result) : receiver;
    }
    replace->getBlock()->getOperations().insert(replace->getIterator(), result);
    replace->erase();
    changed = true;
  }
  if (changed) {
    calls.clear();
    semanticRoot->walk(
        [&](semantic::SVCallExpressionOp call) { calls.push_back(call); });
  }
  return success();
}

void DesignPreparation::freezeRandomization(
    ArrayRef<semantic::SVCallExpressionOp> semanticCalls) {
  if (auto domains = module->getAttrOfType<ArrayAttr>("talos.enum_domains")) {
    for (Attribute attribute : domains) {
      auto domain = dyn_cast<DictionaryAttr>(attribute);
      auto type = domain ? domain.getAs<TypeAttr>("type") : TypeAttr();
      auto values = domain ? domain.getAs<ArrayAttr>("values") : ArrayAttr();
      if (!type || !isa<semantic::EnumType>(type.getValue()) || !values) {
        module.emitError("invalid frozen enum domain inventory");
        signalPassFailure();
        return;
      }
      auto [entry, inserted] =
          frozenEnumDomains.try_emplace(type.getValue(), values);
      // Semantic display names can collide across compilation units. Do not
      // reject unrelated non-random enum uses, or select one domain silently.
      if (!inserted && entry->second != values)
        ambiguousFrozenEnumDomains.insert(type.getValue());
    }
  }
  module->removeAttr("talos.enum_domains");

  // The capture inventory must see class constraints after they have been
  // cloned into their calling code unit. In particular, package and design
  // variables referenced by a class constraint are ordinary unit captures.
  for (auto call : semanticCalls)
    if (call.getHasThisClass())
      freezeVirtualInterfaceReceiverMembers(call, getFirstChild(call),
                                            call.getReferencedSymbolAttr(),
                                            semanticSymbols, builder);
  // An unqualified class builtin uses the enclosing method's this (8.11,
  // lrm-2023.txt:11705–11709). Materialize it before planning mode changes
  // (18.8–18.9, lines 36301–36313 and 36405–36417) and object RNG calls
  // (18.13.3–18.13.5, lines 36752–36782).
  for (semantic::SVCallExpressionOp call : semanticCalls) {
    if (call.getHasThisClass() || call.getIsSystemCall() ||
        !llvm::StringSwitch<bool>(call.getCalleeName())
             .Cases({"rand_mode", "constraint_mode", "srandom", "get_randstate",
                     "set_randstate"},
                    true)
             .Default(false))
      continue;
    auto reference = call.getReferencedSymbolAttr();
    auto symbol = reference ? semanticSymbols.find(reference.getLeafReference())
                            : semanticSymbols.end();
    if (symbol == semanticSymbols.end())
      continue;
    auto target = dyn_cast<semantic::SVSubroutineSymbolOp>(symbol->second);
    if (!target || !target.getIsBuiltin().value_or(false) ||
        !getOwningClass(target))
      continue;
    if (Operation *receiver = createEnclosingThis(call)) {
      // A symbol call places the receiver before arguments. System
      // randomize() appends its receiver after any inline constraints.
      call->getRegion(0).front().push_front(receiver);
      call.setHasThisClass(true);
    }
  }
  // Randomize plans record which constraint blocks and random properties no
  // constraint_mode() or rand_mode() call can disable, so resolve every such
  // call first.
  for (semantic::SVCallExpressionOp call : semanticCalls) {
    freezeConstraintModeContract(call);
    freezeRandModeContract(call);
  }
  for (semantic::SVCallExpressionOp call : semanticCalls)
    if (!freezeRandModeContract(call) && !freezeConstraintModeContract(call) &&
        !freezeObjectRandomDispatch(call))
      freezeRandomizeContract(call);
  if (invalid)
    return abort();

  // Freeze static property selections before capture analysis. Such a member
  // is an addressable class-wide storage root, while its object prefix is only
  // an evaluated qualifier and must not be classified as the assigned base.
  semanticRoot->walk([&](semantic::SVMemberAccessExpressionOp member) {
    freezeVirtualInterfaceReceiverMembers(member, getFirstChild(member),
                                          member.getReferencedSymbol(),
                                          semanticSymbols, builder);
    auto symbol =
        semanticSymbols.find(member.getReferencedSymbol().getLeafReference());
    auto property =
        symbol != semanticSymbols.end()
            ? dyn_cast<semantic::SVClassPropertySymbolOp>(symbol->second)
            : semantic::SVClassPropertySymbolOp{};
    if (property &&
        property.getLifetime() == semantic::SVVariableLifetime::Static)
      sim::mark<sim::metadata::StaticClassProperty>(member);
  });
}

LogicalResult DesignPreparation::collectClassHierarchy(
    semantic::SVClassTypeOp leaf,
    SmallVectorImpl<semantic::SVClassTypeOp> &hierarchy, StringRef purpose) {
  llvm::SmallPtrSet<Operation *, 8> visiting;
  std::function<LogicalResult(semantic::SVClassTypeOp,
                              SmallVectorImpl<semantic::SVClassTypeOp> &)>
      collect = [&](semantic::SVClassTypeOp classType,
                    SmallVectorImpl<semantic::SVClassTypeOp> &result)
      -> LogicalResult {
    auto cached = classHierarchyCache.find(classType);
    if (cached != classHierarchyCache.end()) {
      llvm::append_range(result, cached->second);
      return success();
    }
    if (!visiting.insert(classType).second)
      return classType.emitError("randomization class hierarchy is cyclic");
    SmallVector<semantic::SVClassTypeOp> resolved;
    if (std::optional<Type> baseType = classType.getBaseClass()) {
      auto baseHandle = dyn_cast<semantic::ClassHandleType>(*baseType);
      auto base = baseHandle ? semanticClasses.find(
                                   baseHandle.getClassName().getLeafReference())
                             : semanticClasses.end();
      if (base == semanticClasses.end()) {
        emitError(getSemanticLocation(classType))
            << purpose << " cannot resolve the base class";
        return failure();
      }
      if (failed(collect(base->second, resolved)))
        return failure();
    }
    resolved.push_back(classType);
    visiting.erase(classType);
    auto [entry, inserted] =
        classHierarchyCache.try_emplace(classType, std::move(resolved));
    (void)inserted;
    llvm::append_range(result, entry->second);
    return success();
  };
  return collect(leaf, hierarchy);
}

auto DesignPreparation::getCompatibleConcreteClasses(
    semantic::SVClassTypeOp declaredClass, StringRef purpose)
    -> FailureOr<SmallVector<CompatibleConcreteClass>> {
  auto cached = compatibleConcreteClassCache.find(declaredClass);
  if (cached != compatibleConcreteClassCache.end())
    return cached->second;
  SmallVector<CompatibleConcreteClass> compatibleClasses;
  StringRef targetInterface;
  if (declaredClass.getIsInterface())
    targetInterface =
        cast<semantic::ClassHandleType>(declaredClass.getSemanticType())
            .getClassName()
            .getLeafReference();
  for (semantic::SVClassTypeOp candidate : classSources) {
    if (candidate.getIsAbstract() || candidate.getIsInterface())
      continue;
    SmallVector<semantic::SVClassTypeOp> hierarchy;
    if (failed(collectClassHierarchy(candidate, hierarchy, purpose)))
      return failure();
    bool compatible = llvm::is_contained(hierarchy, declaredClass);
    if (!compatible && !targetInterface.empty())
      for (semantic::SVClassTypeOp hierarchyClass : hierarchy) {
        for (Attribute attribute : hierarchyClass.getImplementedInterfaces()) {
          auto type = dyn_cast<TypeAttr>(attribute);
          auto interface =
              type ? dyn_cast<semantic::ClassHandleType>(type.getValue())
                   : semantic::ClassHandleType{};
          if (interface &&
              interface.getClassName().getLeafReference() == targetInterface) {
            compatible = true;
            break;
          }
        }
        if (compatible)
          break;
      }
    if (compatible)
      compatibleClasses.push_back(
          {candidate, static_cast<unsigned>(hierarchy.size())});
  }
  compatibleConcreteClassCache.try_emplace(declaredClass, compatibleClasses);
  return compatibleClasses;
}

// A constraint may call a side-effect-free function through a state object
// (18.5.11, lrm-2023.txt:35533–35546). Keep that receiver and inventory
// every implementation a virtual call could dispatch to.
FailureOr<RandomConstraintCallTarget>
DesignPreparation::resolveConstraintHelperReceiver(
    semantic::SVCallExpressionOp call, semantic::SVSubroutineSymbolOp target,
    Operation *receiver) {
  auto type = receiver->getAttrOfType<TypeAttr>("semantic_type");
  // A call through a virtual interface runs the function of the instance that
  // the handle selects then (IEEE 1800-2023 25.9).
  if (type && isa<semantic::VirtualInterfaceType>(type.getValue())) {
    RandomConstraintCallTarget result{target, {}};
    for (const PreparedVirtualInterfaceCallee *callee :
         preparedUnits.resolveVirtualInterfaceCallees(call)) {
      auto function = dyn_cast<semantic::SVSubroutineSymbolOp>(callee->source);
      if (!function) {
        result.receiverMethods.clear();
        break;
      }
      if (!llvm::is_contained(result.receiverMethods, function))
        result.receiverMethods.push_back(function);
    }
    if (result.receiverMethods.empty()) {
      emitError(getSemanticLocation(call))
          << "constraint function call through a virtual interface has no "
             "instance that provides the function";
      return failure();
    }
    return result;
  }
  auto handle = type ? dyn_cast<semantic::ClassHandleType>(type.getValue())
                     : semantic::ClassHandleType{};
  auto declaredClass =
      handle ? semanticClasses.find(handle.getClassName().getLeafReference())
             : semanticClasses.end();
  if (declaredClass == semanticClasses.end()) {
    emitError(getSemanticLocation(call))
        << "constraint instance function has no typed receiver";
    return failure();
  }
  if (!target.getIsVirtual().value_or(false) || call.getIsSuperClass())
    return RandomConstraintCallTarget{target, {target}};

  // A method of an interface class has no slot. The method of the same name
  // that the object's class declares or inherits implements it (IEEE 1800-2023
  // 8.26).
  semantic::SVClassTypeOp owner = getOwningClass(target);
  bool interfaceMethod = owner && owner.getIsInterface();
  auto slot = virtualMethodSlots.find(target);
  if (!interfaceMethod &&
      (slot == virtualMethodSlots.end() || slot->second == UINT32_MAX)) {
    emitError(getSemanticLocation(call))
        << "constraint helper function has no virtual dispatch slot";
    return failure();
  }
  auto classes = getCompatibleConcreteClasses(declaredClass->second,
                                              "constraint helper dispatch");
  if (failed(classes))
    return failure();
  RandomConstraintCallTarget result{target, {}};
  for (const auto &candidate : *classes) {
    SmallVector<semantic::SVClassTypeOp> hierarchy;
    if (failed(collectClassHierarchy(candidate.classType, hierarchy,
                                     "constraint helper dispatch")))
      return failure();
    semantic::SVSubroutineSymbolOp method;
    for (semantic::SVClassTypeOp classType : llvm::reverse(hierarchy)) {
      for (Operation *member : getChildren(classType)) {
        auto override = getClassMethod(member);
        if (!override || !override.getIsVirtual().value_or(false))
          continue;
        auto candidateSlot = virtualMethodSlots.find(override);
        if (interfaceMethod ? override.getName() == target.getName()
                            : candidateSlot != virtualMethodSlots.end() &&
                                  candidateSlot->second == slot->second) {
          method = override;
          break;
        }
      }
      if (method)
        break;
    }
    if (!method) {
      emitError(getSemanticLocation(call))
          << "constraint helper dispatch has no concrete method";
      return failure();
    }
    if (!llvm::is_contained(result.receiverMethods, method))
      result.receiverMethods.push_back(method);
  }
  if (result.receiverMethods.empty()) {
    emitError(getSemanticLocation(call))
        << "constraint helper dispatch has no concrete receiver class";
    return failure();
  }
  return result;
}

void DesignPreparation::collectEffectiveConstraints(
    ArrayRef<semantic::SVClassTypeOp> hierarchy,
    SmallVectorImpl<EffectiveConstraintGroup> &groups) {
  llvm::StringMap<unsigned> namedIndices;
  for (auto [depth, classType] : llvm::enumerate(hierarchy)) {
    for (auto [position, member] : llvm::enumerate(getChildren(classType))) {
      auto constraint = dyn_cast<semantic::SVConstraintBlockSymbolOp>(member);
      if (!constraint)
        continue;
      constraintDeclarationOrder[constraint] = {depth, position};
      std::optional<StringRef> name = constraint.getName();
      if (!name) {
        groups.push_back({constraint});
        continue;
      }
      auto [entry, inserted] =
          namedIndices.try_emplace(*name, static_cast<unsigned>(groups.size()));
      if (inserted) {
        groups.push_back({constraint});
        continue;
      }
      EffectiveConstraintGroup &group = groups[entry->second];
      if (!constraint.getIsExtends().value_or(false))
        group.clear();
      group.push_back(constraint);
    }
  }
}

bool DesignPreparation::isConstraintModeFixed(
    const EffectiveConstraintGroup &group) {
  auto blockControlled =
      [](const llvm::DenseMap<mlir::Operation *, llvm::StringSet<>> &map,
         mlir::Operation *cls, StringRef name) {
        auto found = map.find(cls);
        return found != map.end() && found->second.contains(name);
      };
  return llvm::all_of(group, [&](semantic::SVConstraintBlockSymbolOp block) {
    std::optional<StringRef> name = block.getName();
    if (!name)
      return false;
    auto owner =
        dyn_cast_or_null<semantic::SVClassTypeOp>(block->getParentOp());
    if (!owner)
      return false;
    SmallVector<semantic::SVClassTypeOp> hierarchy;
    if (failed(collectClassHierarchy(owner, hierarchy, "constraint_mode")))
      return false;
    if (modeControlledAncestors.contains(owner) ||
        blockControlled(modeControlledAncestorBlocks, owner, *name))
      return false;
    return llvm::none_of(hierarchy, [&](semantic::SVClassTypeOp ancestor) {
      return modeControlledClasses.contains(ancestor) ||
             blockControlled(modeControlledClassBlocks, ancestor, *name);
    });
  });
}

std::optional<StringRef>
DesignPreparation::getReferencedConstant(Operation *value) {
  auto reference = value->getAttrOfType<SymbolRefAttr>("referenced_symbol");
  auto symbol = reference ? semanticSymbols.find(reference.getLeafReference())
                          : semanticSymbols.end();
  if (symbol == semanticSymbols.end() ||
      !isa<semantic::SVParameterSymbolOp, semantic::SVEnumValueSymbolOp,
           semantic::SVSpecparamSymbolOp>(symbol->second))
    return std::nullopt;
  auto constant = symbol->second->getAttrOfType<StringAttr>("constant_value");
  return constant ? std::optional<StringRef>(constant.getValue())
                  : std::nullopt;
}

bool DesignPreparation::canDisable(semantic::SVCallExpressionOp call) {
  SmallVector<Operation *> children = getChildren(call);
  if (children.size() < 2)
    return false;
  std::optional<APSInt> on =
      evaluateRandomConstantOperand(children[1], [&](Operation *value) {
        return getReferencedConstant(value);
      });
  return !on || !on->isOne();
}

std::pair<uint64_t, uint64_t>
DesignPreparation::getSelectedLeaves(Type array,
                                     ArrayRef<Operation *> selects) {
  uint64_t first = 0;
  auto layout = getFixedRandomArrayLayout(array);
  uint64_t count = layout ? layout->elementCount : 1;
  Type type = array;
  for (Operation *select : selects) {
    SmallVector<Operation *> operands = getChildren(select);
    auto dimension = dyn_cast<sim::UnpackedArrayType>(type);
    if (!dimension || operands.size() != 2)
      break;
    std::optional<APSInt> index =
        evaluateRandomConstantOperand(operands[1], [&](Operation *value) {
          return getReferencedConstant(value);
        });
    std::optional<unsigned> ordinal =
        index && index->isSignedIntN(64)
            ? sim::getArrayElementOrdinal(dimension, index->getSExtValue())
            : std::nullopt;
    if (!ordinal)
      break;
    count /= sim::getAggregateNumElements(dimension);
    first += *ordinal * count;
    type = dimension.getElementType();
  }
  return {first, count};
}

bool DesignPreparation::isRandModeFixed(
    semantic::SVClassPropertySymbolOp property, ArrayRef<int64_t> structurePath,
    uint64_t leaf) {
  if (!property)
    return false;
  auto controlled = randModeControlledProperties.find(property);
  if (controlled != randModeControlledProperties.end() &&
      llvm::any_of(controlled->second, [&](const RandModeSelection &selection) {
        ArrayRef<int64_t> selected = selection.structurePath;
        if (selected.size() > structurePath.size() ||
            selected != structurePath.take_front(selected.size()))
          return false;
        return selected.size() < structurePath.size() ||
               (leaf >= selection.firstLeaf &&
                leaf - selection.firstLeaf < selection.leafCount);
      }))
    return false;
  return isRandModeFixedByClass(property);
}

bool DesignPreparation::isRandModeFixed(
    semantic::SVClassPropertySymbolOp property) {
  return property && !randModeControlledProperties.contains(property) &&
         isRandModeFixedByClass(property);
}

bool DesignPreparation::isRandModeFixedByClass(
    semantic::SVClassPropertySymbolOp property) {
  auto owner =
      dyn_cast_or_null<semantic::SVClassTypeOp>(property->getParentOp());
  if (!owner)
    return false;
  SmallVector<semantic::SVClassTypeOp> hierarchy;
  if (failed(collectClassHierarchy(owner, hierarchy, "rand_mode")))
    return false;
  return !randModeControlledAncestors.contains(owner) &&
         llvm::none_of(hierarchy, [&](semantic::SVClassTypeOp ancestor) {
           return randModeControlledClasses.contains(ancestor);
         });
}

FailureOr<SmallVector<int64_t>>
DesignPreparation::collectStaticConstraintStorages(
    ArrayRef<EffectiveConstraintGroup> groups, Location location) {
  SmallVector<int64_t> storages;
  storages.reserve(groups.size());
  for (const EffectiveConstraintGroup &group : groups) {
    semantic::SVConstraintBlockSymbolOp constraint =
        group.empty() ? semantic::SVConstraintBlockSymbolOp{} : group.back();
    if (!constraint || !constraint.getIsStatic().value_or(false)) {
      storages.push_back(-1);
      continue;
    }
    auto storage = sim::get<sim::metadata::StaticConstraintStorage>(constraint);
    if (!storage || storage.getValue().isNegative() ||
        storage.getValue().getActiveBits() > 63) {
      emitError(location)
          << "static constraint block has no valid shared mode storage";
      return failure();
    }
    storages.push_back(static_cast<int64_t>(storage.getValue().getZExtValue()));
  }
  return storages;
}

FailureOr<bool> DesignPreparation::hasObservableRandomizationBehavior(
    semantic::SVClassTypeOp classType) {
  auto cached = randomizationBehaviorCache.find(classType);
  if (cached != randomizationBehaviorCache.end())
    return cached->second;
  SmallVector<semantic::SVClassTypeOp> hierarchy;
  if (failed(collectClassHierarchy(classType, hierarchy,
                                   "randomization behavior analysis")))
    return failure();
  for (semantic::SVClassTypeOp hierarchyClass : hierarchy)
    for (Operation *member : getChildren(hierarchyClass)) {
      if (auto property = dyn_cast<semantic::SVClassPropertySymbolOp>(member);
          property && property.getRandMode() != semantic::SVRandMode::None) {
        randomizationBehaviorCache[classType] = true;
        return true;
      }
      if (auto method = getClassMethod(member);
          method && method.getIsPrePostRandomize().value_or(false) &&
          !method.getIsBuiltin().value_or(false)) {
        randomizationBehaviorCache[classType] = true;
        return true;
      }
    }
  SmallVector<EffectiveConstraintGroup> effectiveConstraints;
  collectEffectiveConstraints(hierarchy, effectiveConstraints);
  bool hasBehavior = !effectiveConstraints.empty();
  randomizationBehaviorCache[classType] = hasBehavior;
  return hasBehavior;
}

Operation *DesignPreparation::createEnclosingThis(Operation *user) {
  auto method = user->getParentOfType<semantic::SVSubroutineSymbolOp>();
  std::optional<SymbolRefAttr> reference =
      method ? method.getThisVariableSymbol() : std::nullopt;
  auto symbol = reference ? semanticSymbols.find(reference->getLeafReference())
                          : semanticSymbols.end();
  if (symbol == semanticSymbols.end()) {
    // A static method has no implicit this (8.10, lrm-2023.txt:11661–11681).
    auto diagnostic = emitError(getSemanticLocation(user));
    if (auto call = dyn_cast<semantic::SVCallExpressionOp>(user))
      diagnostic << call.getCalleeName() << "() ";
    else
      diagnostic << "a class member ";
    if (method && method.getIsStatic().value_or(false))
      diagnostic << "has no implicit this in a static class method";
    else
      diagnostic << "without a receiver requires an enclosing class method";
    invalid = true;
    return nullptr;
  }
  OperationState state(user->getLoc(),
                       semantic::SVNamedValueExpressionOp::getOperationName());
  for (StringRef name : {"node_id", "original_source_range", "source_range",
                         "source_file", "source_end_line", "source_end_column"})
    if (Attribute value = user->getAttr(name))
      state.addAttribute(name, value);
  state.addAttribute("is_signed", builder.getBoolAttr(false));
  state.addAttribute("referenced_symbol", *reference);
  if (Attribute path = symbol->second->getAttr("hierarchical_name"))
    state.addAttribute("referenced_path", path);
  state.addAttribute("semantic_type", symbol->second->getAttr("semantic_type"));
  state.addRegion()->push_back(new Block());
  return Operation::create(state);
}

LogicalResult
DesignPreparation::bindCallerNames(Operation *constraints,
                                   ArrayRef<semantic::SVClassTypeOp> randomized,
                                   Operation *randomizedObject) {
  auto method = constraints->getParentOfType<semantic::SVSubroutineSymbolOp>();
  auto randomizedName =
      dyn_cast_or_null<semantic::SVNamedValueExpressionOp>(randomizedObject);
  SymbolRefAttr randomizedReference =
      randomizedName ? randomizedName.getReferencedSymbolAttr()
                     : SymbolRefAttr{};
  // this.randomize() randomizes the object that local:: names.
  bool sameObject = randomizedReference && method &&
                    method.getThisVariableSymbol() == randomizedReference;
  SmallVector<Operation *> names;
  constraints->walk([&](Operation *node) {
    if (sameObject)
      node->removeAttr(localScopeAttrName);
    bool local = node->hasAttr(localScopeAttrName);
    auto call = dyn_cast<semantic::SVCallExpressionOp>(node);
    if (call ? call.getHasThisClass() || call.getIsSystemCall() ||
                   call.getIsSuperClass()
             : !isa<semantic::SVNamedValueExpressionOp>(node))
      return;
    auto reference = node->getAttrOfType<SymbolRefAttr>("referenced_symbol");
    Operation *symbol =
        reference ? semanticSymbols.lookup(reference.getLeafReference())
                  : nullptr;
    auto target = dyn_cast_or_null<semantic::SVSubroutineSymbolOp>(symbol);
    auto property = dyn_cast_or_null<semantic::SVClassPropertySymbolOp>(symbol);
    semantic::SVClassTypeOp owner =
        symbol ? getOwningClass(symbol) : semantic::SVClassTypeOp{};
    bool inherited = llvm::is_contained(randomized, owner);
    if (call) {
      if (owner && target && !target.getIsStatic().value_or(false) &&
          !target.getIsBuiltin().value_or(false) && (local || !inherited))
        names.push_back(node);
      return;
    }
    // Only a property that the randomized object has too is ambiguous. In
    // obj.randomize(), local::obj is that object (18.7.1), as is an obj that
    // is none of its own properties.
    bool ambiguous =
        property && inherited &&
        property.getLifetime() != semantic::SVVariableLifetime::Static;
    if (reference && reference == randomizedReference && (local || !ambiguous))
      node->setAttr(randomizedObjectAttrName, builder.getUnitAttr());
    else if (local && ambiguous)
      names.push_back(node);
  });
  for (Operation *node : names) {
    Operation *receiver = createEnclosingThis(node);
    if (!receiver)
      return failure();
    receiver->setAttr(localScopeAttrName, builder.getUnitAttr());
    if (auto call = dyn_cast<semantic::SVCallExpressionOp>(node)) {
      call->getRegion(0).front().push_front(receiver);
      call.setHasThisClass(true);
      continue;
    }
    OperationState state(
        node->getLoc(),
        semantic::SVMemberAccessExpressionOp::getOperationName());
    state.addAttributes(node->getAttrs());
    state.addAttribute(
        "member_name",
        semanticSymbols
            .lookup(node->getAttrOfType<SymbolRefAttr>("referenced_symbol")
                        .getLeafReference())
            ->getAttr("name"));
    state.addRegion()->push_back(new Block());
    Operation *member = Operation::create(state);
    member->removeAttr(localScopeAttrName);
    member->getRegion(0).front().push_back(receiver);
    node->getBlock()->getOperations().insert(node->getIterator(), member);
    node->erase();
  }
  return success();
}

// Preserve the distinction between the class-wide rand_mode builtin and a
// property rand_mode builtin while the semantic declarations still exist.
// The latter also needs the property's stable base-first randomization-plan
// index; the unit pass sees only lowered class fields after preparation.
bool DesignPreparation::freezeRandModeContract(
    semantic::SVCallExpressionOp call) {
  if (call.getCalleeName() != "rand_mode")
    return false;
  if (sim::has<sim::metadata::RandMode>(call))
    return true;

  SmallVector<Operation *> callChildren = getChildren(call);
  if (callChildren.empty())
    return false;
  // IEEE 1800-2023 18.8: when the receiver names a rand class handle,
  // object.random_variable.rand_mode(bit) changes only that variable's
  // mode, not the modes inside the object it refers to. Slang binds such a
  // call to the referenced class's object-wide builtin.
  auto namesRandomVariable = [&](Operation *receiver) {
    while (isa<semantic::SVElementSelectExpressionOp>(receiver)) {
      SmallVector<Operation *> operands = getChildren(receiver);
      if (operands.size() != 2)
        return false;
      receiver = operands.front();
    }
    if (!isa<semantic::SVMemberAccessExpressionOp,
             semantic::SVNamedValueExpressionOp>(receiver))
      return false;
    auto reference =
        receiver->getAttrOfType<SymbolRefAttr>("referenced_symbol");
    auto symbol = reference ? semanticSymbols.find(reference.getLeafReference())
                            : semanticSymbols.end();
    auto property =
        symbol != semanticSymbols.end()
            ? dyn_cast<semantic::SVClassPropertySymbolOp>(symbol->second)
            : semantic::SVClassPropertySymbolOp{};
    return property && property.getRandMode() != semantic::SVRandMode::None;
  };
  if (!call.getIsSystemCall() &&
      !(call.getHasThisClass() && namesRandomVariable(callChildren.front()))) {
    auto reference = call->getAttrOfType<SymbolRefAttr>("referenced_symbol");
    auto symbol = reference ? semanticSymbols.find(reference.getLeafReference())
                            : semanticSymbols.end();
    auto target = symbol != semanticSymbols.end()
                      ? dyn_cast<semantic::SVSubroutineSymbolOp>(symbol->second)
                      : semantic::SVSubroutineSymbolOp{};
    if (!target || !target.getIsBuiltin().value_or(false) ||
        target.getName().value_or("") != "rand_mode" || !getOwningClass(target))
      return false;
    sim::mark<sim::metadata::RandMode>(call);

    semantic::SVClassTypeOp owner = getOwningClass(target);
    SmallVector<semantic::SVClassTypeOp> ownerHierarchy;
    if (failed(collectClassHierarchy(owner, ownerHierarchy, "rand_mode"))) {
      invalid = true;
      return true;
    }
    if (canDisable(call)) {
      randModeControlledClasses.insert(owner);
      randModeControlledAncestors.insert(ownerHierarchy.begin(),
                                         ownerHierarchy.end());
    }
    struct DynamicClass {
      semantic::SVClassTypeOp type;
      unsigned depth;
      SmallVector<int64_t> staticModeStorages;
      SmallVector<Attribute> elementFields;
    };
    SmallVector<DynamicClass> compatible;
    bool hasAdditionalModes = false;
    for (semantic::SVClassTypeOp candidate : classSources) {
      if (candidate.getIsAbstract() || candidate.getIsInterface())
        continue;
      SmallVector<semantic::SVClassTypeOp> hierarchy;
      if (failed(collectClassHierarchy(candidate, hierarchy, "rand_mode"))) {
        invalid = true;
        return true;
      }
      if (!llvm::is_contained(hierarchy, owner))
        continue;
      SmallVector<int64_t> storages;
      SmallVector<Attribute> elementFields;
      for (semantic::SVClassTypeOp current : hierarchy) {
        for (Operation *member : getChildren(current)) {
          auto property = dyn_cast<semantic::SVClassPropertySymbolOp>(member);
          if (!property || property.getRandMode() == semantic::SVRandMode::None)
            continue;
          FailureOr<Type> propertyType = queryNormalizedSemanticType(property);
          auto layout = succeeded(propertyType)
                            ? getFixedRandomArrayLayout(*propertyType)
                            : std::nullopt;
          auto bitmap = sim::get<sim::metadata::RandomArrayModeField>(property);
          auto elementStorage =
              sim::get<sim::metadata::StaticRandomArrayModeStorage>(property);
          if (layout && (bitmap || elementStorage))
            elementFields.push_back(sim::RandomElementModesAttr::get(
                context, layout->elementCount, bitmap,
                bitmap ? std::nullopt
                       : std::optional<uint64_t>(
                             elementStorage.getValue().getZExtValue())));
          if (auto members =
                  sim::get<sim::metadata::RandomStructMembers>(property))
            for (auto member :
                 members.getAsRange<sim::RandomStructMemberAttr>()) {
              auto memberLayout = getFixedRandomArrayLayout(member.getType());
              FlatSymbolRefAttr memberBitmap = member.getElementModeField();
              std::optional<uint64_t> memberStorage =
                  member.getElementModeStorage();
              if (!memberLayout || (!memberBitmap && !memberStorage))
                continue;
              elementFields.push_back(sim::RandomElementModesAttr::get(
                  context, memberLayout->elementCount, memberBitmap,
                  memberBitmap ? std::nullopt : memberStorage));
            }
          if (property.getLifetime() != semantic::SVVariableLifetime::Static)
            continue;
          auto storage =
              sim::get<sim::metadata::StaticRandomModeStorage>(property);
          if (!storage || storage.getValue().isNegative() ||
              storage.getValue().getActiveBits() > 63) {
            emitError(getSemanticLocation(property))
                << "static random property has no valid shared rand_mode "
                   "storage";
            invalid = true;
            return true;
          }
          storages.push_back(
              static_cast<int64_t>(storage.getValue().getZExtValue()));
        }
      }
      hasAdditionalModes |= !storages.empty() || !elementFields.empty();
      compatible.push_back({candidate, static_cast<unsigned>(hierarchy.size()),
                            std::move(storages), std::move(elementFields)});
    }
    if (hasAdditionalModes) {
      llvm::sort(compatible,
                 [&](const DynamicClass &lhs, const DynamicClass &rhs) {
                   if (lhs.depth != rhs.depth)
                     return lhs.depth > rhs.depth;
                   return classSymbols.lookup(lhs.type).getValue() <
                          classSymbols.lookup(rhs.type).getValue();
                 });
      SmallVector<Attribute> dispatch;
      for (const DynamicClass &entry : compatible) {
        StringAttr className = classSymbols.lookup(entry.type);
        if (!className) {
          emitError(getSemanticLocation(entry.type))
              << "rand_mode dispatch class has no prepared symbol";
          invalid = true;
          return true;
        }
        FlatSymbolRefAttr classSymbol =
            FlatSymbolRefAttr::get(context, className.getValue());
        dispatch.push_back(sim::RandModeDispatchAttr::get(
            context, classSymbol,
            builder.getDenseI64ArrayAttr(entry.staticModeStorages),
            builder.getArrayAttr(entry.elementFields)));
      }
      sim::set<sim::metadata::RandModeStaticDispatch>(
          call, builder.getArrayAttr(dispatch));
    }
    return true;
  }

  Operation *propertyExpression = callChildren.front();
  SmallVector<Operation *> selects;
  while (isa<semantic::SVElementSelectExpressionOp>(propertyExpression)) {
    SmallVector<Operation *> operands = getChildren(propertyExpression);
    if (operands.size() != 2)
      return false;
    selects.push_back(propertyExpression);
    propertyExpression = operands.front();
  }
  std::reverse(selects.begin(), selects.end());
  SmallVector<int64_t> structurePath;
  while (isa<semantic::SVMemberAccessExpressionOp>(propertyExpression)) {
    auto operands = getChildren(propertyExpression);
    auto type = operands.size() == 1
                    ? operands.front()->getAttrOfType<TypeAttr>("semantic_type")
                    : TypeAttr{};
    auto structure =
        type ? dyn_cast<semantic::SourceAggregateType>(type.getValue())
             : semantic::SourceAggregateType{};
    if (!structure || structure.getIsPacked() || structure.getIsUnion())
      break;
    auto ordinal =
        propertyExpression->getAttrOfType<IntegerAttr>("field_ordinal");
    if (!ordinal || ordinal.getValue().isNegative() ||
        ordinal.getValue().getActiveBits() > 31) {
      emitError(getSemanticLocation(call))
          << "structure rand_mode member path is malformed";
      invalid = true;
      return true;
    }
    structurePath.insert(structurePath.begin(), ordinal.getInt());
    propertyExpression = operands.front();
  }
  auto member =
      dyn_cast<semantic::SVMemberAccessExpressionOp>(propertyExpression);
  auto named = dyn_cast<semantic::SVNamedValueExpressionOp>(propertyExpression);
  auto reference = member || named
                       ? propertyExpression->getAttrOfType<SymbolRefAttr>(
                             "referenced_symbol")
                       : SymbolRefAttr{};
  auto symbol = reference ? semanticSymbols.find(reference.getLeafReference())
                          : semanticSymbols.end();
  auto property =
      symbol != semanticSymbols.end()
          ? dyn_cast<semantic::SVClassPropertySymbolOp>(symbol->second)
          : semantic::SVClassPropertySymbolOp{};
  if (!property)
    return false;
  if (property.getRandMode() == semantic::SVRandMode::None) {
    emitError(getSemanticLocation(call))
        << "rand_mode selects a variable that is not declared rand or randc";
    invalid = true;
    return true;
  }

  auto owner =
      dyn_cast_or_null<semantic::SVClassTypeOp>(property->getParentOp());
  if (!owner)
    return false;
  SmallVector<semantic::SVClassTypeOp> hierarchy;
  if (failed(collectClassHierarchy(owner, hierarchy, "rand_mode"))) {
    invalid = true;
    return true;
  }

  unsigned propertyIndex = 0;
  bool found = false;
  for (semantic::SVClassTypeOp classType : hierarchy) {
    for (Operation *classMember : getChildren(classType)) {
      auto candidate = dyn_cast<semantic::SVClassPropertySymbolOp>(classMember);
      if (!candidate || candidate.getRandMode() == semantic::SVRandMode::None)
        continue;
      if (candidate == property) {
        found = true;
        break;
      }
      ++propertyIndex;
      if (auto members =
              sim::get<sim::metadata::RandomStructMembers>(candidate))
        propertyIndex += members.size();
    }
    if (found)
      break;
  }
  if (!found || propertyIndex >= 64) {
    emitError(getSemanticLocation(call))
        << "property rand_mode exceeds the 64-property executable boundary";
    invalid = true;
    return true;
  }
  sim::mark<sim::metadata::RandMode>(call);
  FailureOr<Type> propertyType = getNormalizedSemanticType(property);
  FlatSymbolRefAttr selectedBitmap;
  IntegerAttr selectedStorage;
  if (auto members = sim::get<sim::metadata::RandomStructMembers>(property)) {
    bool isStatic =
        property.getLifetime() == semantic::SVVariableLifetime::Static;
    uint64_t rootBit = uint64_t{1} << (isStatic ? 0 : propertyIndex);
    uint64_t familyMask = 0;
    uint64_t selectionMask = structurePath.empty() ? rootBit : 0;
    SmallVector<Attribute> elementFields;
    for (auto [index, member] :
         llvm::enumerate(members.getAsRange<sim::RandomStructMemberAttr>())) {
      uint64_t modeIndex = isStatic ? index + 1 : member.getModeIndex();
      if (modeIndex >= 64) {
        emitError(getSemanticLocation(call))
            << "structure rand_mode exceeds its 64-bit mode inventory";
        invalid = true;
        return true;
      }
      uint64_t bit = uint64_t{1} << modeIndex;
      familyMask |= bit;
      ArrayRef<int64_t> path = member.getPath().asArrayRef();
      if (structurePath.size() > path.size() ||
          !llvm::equal(ArrayRef<int64_t>(structurePath),
                       path.take_front(structurePath.size())))
        continue;
      selectionMask |= bit;
      FlatSymbolRefAttr bitmap = member.getElementModeField();
      IntegerAttr storage;
      if (std::optional<uint64_t> elementStorage =
              member.getElementModeStorage())
        storage = builder.getI64IntegerAttr(*elementStorage);
      Type type = member.getType();
      if (path.size() == structurePath.size()) {
        propertyType = type;
        selectedBitmap = bitmap;
        selectedStorage = storage;
      }
      if (selects.empty())
        if (auto layout = getFixedRandomArrayLayout(type);
            layout && (bitmap || storage))
          elementFields.push_back(sim::RandomElementModesAttr::get(
              context, layout->elementCount, bitmap,
              bitmap ? std::nullopt
                     : std::optional<uint64_t>(
                           storage.getValue().getZExtValue())));
    }
    FailureOr<Type> selectedType =
        queryNormalizedSemanticType(callChildren.front());
    if ((!structurePath.empty() && !selectionMask) ||
        (callChildren.size() == 1 && succeeded(selectedType) &&
         isa<sim::UnpackedStructType, sim::UnpackedArrayType>(*selectedType))) {
      emitError(getSemanticLocation(call))
          << (!selectionMask
                  ? "rand_mode selects a structure member that is not "
                    "declared rand or randc"
                  : "rand_mode() queries require a singular random member");
      invalid = true;
      return true;
    }
    sim::set<sim::metadata::RandModeStructDepth>(
        call, builder.getI32IntegerAttr(structurePath.size()));
    sim::set<sim::metadata::RandModeSelectionMask>(
        call,
        builder.getIntegerAttr(builder.getI64Type(), APInt(64, selectionMask)));
    sim::set<sim::metadata::RandModeAncestorMask>(
        call,
        builder.getIntegerAttr(builder.getI64Type(),
                               APInt(64, structurePath.empty() ? 0 : rootBit)));
    sim::set<sim::metadata::RandModeFamilyMask>(
        call,
        builder.getIntegerAttr(builder.getI64Type(), APInt(64, familyMask)));
    if (!elementFields.empty())
      sim::set<sim::metadata::RandModeStructElementFields>(
          call, builder.getArrayAttr(elementFields));
  } else if (!structurePath.empty()) {
    emitError(getSemanticLocation(call))
        << "rand_mode structure has no qualified member inventory";
    invalid = true;
    return true;
  }
  if (canDisable(call)) {
    RandModeSelection selection;
    selection.structurePath.assign(structurePath.begin(), structurePath.end());
    if (!selects.empty() && succeeded(propertyType))
      std::tie(selection.firstLeaf, selection.leafCount) =
          getSelectedLeaves(*propertyType, selects);
    randModeControlledProperties[property].push_back(std::move(selection));
  }
  auto arrayLayout = succeeded(propertyType)
                         ? getFixedRandomArrayLayout(*propertyType)
                         : std::nullopt;
  if (arrayLayout) {
    FailureOr<Type> selectedType =
        queryNormalizedSemanticType(callChildren.front());
    if (callChildren.size() == 1 && succeeded(selectedType) &&
        isa<sim::UnpackedArrayType>(*selectedType)) {
      emitError(getSemanticLocation(call))
          << "rand_mode() queries require a singular array element";
      invalid = true;
      return true;
    }
    auto bitmap = selectedBitmap
                      ? selectedBitmap
                      : sim::get<sim::metadata::RandomArrayModeField>(property);
    auto storage =
        selectedStorage
            ? selectedStorage
            : sim::get<sim::metadata::StaticRandomArrayModeStorage>(property);
    if (!bitmap && !storage) {
      emitError(getSemanticLocation(call))
          << "array rand_mode has no element mode inventory";
      invalid = true;
      return true;
    }
    if (bitmap)
      sim::set<sim::metadata::RandModeArrayField>(call, bitmap);
    else
      sim::set<sim::metadata::RandModeArrayStorage>(call, storage);
    sim::set<sim::metadata::RandModeArrayType>(call,
                                               TypeAttr::get(*propertyType));
  } else if (!selects.empty()) {
    emitError(getSemanticLocation(call))
        << "selected rand_mode requires a fixed unpacked numeric array";
    invalid = true;
    return true;
  }
  if (property.getLifetime() == semantic::SVVariableLifetime::Static) {
    auto storage = sim::get<sim::metadata::StaticRandomModeStorage>(property);
    if (!storage || storage.getValue().isNegative() ||
        storage.getValue().getActiveBits() > 63) {
      emitError(getSemanticLocation(call))
          << "static property rand_mode has no valid shared storage";
      invalid = true;
      return true;
    }
    sim::set<sim::metadata::RandModeStaticStorage>(call, storage);
  } else {
    sim::set<sim::metadata::RandModeProperty>(
        call, builder.getI32IntegerAttr(propertyIndex));
  }
  return true;
}

// A class-wide constraint_mode call is a builtin method, while a named
// constraint-block call is represented as a system call whose first child
// is a member access. Freeze both forms and assign named blocks the same
// base-first index used by the effective inherited constraint set.
bool DesignPreparation::freezeConstraintModeContract(
    semantic::SVCallExpressionOp call) {
  if (call.getCalleeName() != "constraint_mode")
    return false;
  if (sim::has<sim::metadata::ConstraintMode>(call))
    return true;

  SmallVector<Operation *> callChildren = getChildren(call);
  if (callChildren.empty())
    return false;
  if (!call.getIsSystemCall()) {
    auto reference = call->getAttrOfType<SymbolRefAttr>("referenced_symbol");
    auto symbol = reference ? semanticSymbols.find(reference.getLeafReference())
                            : semanticSymbols.end();
    auto target = symbol != semanticSymbols.end()
                      ? dyn_cast<semantic::SVSubroutineSymbolOp>(symbol->second)
                      : semantic::SVSubroutineSymbolOp{};
    if (!target || !target.getIsBuiltin().value_or(false) ||
        target.getName().value_or("") != "constraint_mode" ||
        !getOwningClass(target))
      return false;
    semantic::SVClassTypeOp owner = getOwningClass(target);
    SmallVector<semantic::SVClassTypeOp> hierarchy;
    if (failed(collectClassHierarchy(owner, hierarchy, "constraint_mode"))) {
      invalid = true;
      return true;
    }
    if (canDisable(call)) {
      modeControlledClasses.insert(owner);
      modeControlledAncestors.insert(hierarchy.begin(), hierarchy.end());
    }
    SmallVector<EffectiveConstraintGroup> groups;
    collectEffectiveConstraints(hierarchy, groups);
    if (groups.size() > 64) {
      emitError(getSemanticLocation(call))
          << "constraint_mode exceeds the 64-block executable boundary";
      invalid = true;
      return true;
    }
    FailureOr<SmallVector<int64_t>> staticStorages =
        collectStaticConstraintStorages(groups, getSemanticLocation(call));
    if (failed(staticStorages)) {
      invalid = true;
      return true;
    }
    sim::mark<sim::metadata::ConstraintMode>(call);
    sim::set<sim::metadata::ConstraintModeStaticStorages>(
        call, builder.getDenseI64ArrayAttr(*staticStorages));
    return true;
  }

  // IEEE 1800-2017 18.9: the receiver names a constraint block, which a
  // method of the owning class may name on its own. The frontend spells the
  // qualified form as a member access and the implicit-`this` form as a
  // direct reference to the block symbol; both identify the same block.
  auto member =
      dyn_cast<semantic::SVMemberAccessExpressionOp>(callChildren.front());
  auto implicitReceiver =
      dyn_cast<semantic::SVArbitrarySymbolExpressionOp>(callChildren.front());
  auto reference =
      member ? member->getAttrOfType<SymbolRefAttr>("referenced_symbol")
      : implicitReceiver
          ? implicitReceiver->getAttrOfType<SymbolRefAttr>("referenced_symbol")
          : SymbolRefAttr{};
  auto symbol = reference ? semanticSymbols.find(reference.getLeafReference())
                          : semanticSymbols.end();
  auto constraint =
      symbol != semanticSymbols.end()
          ? dyn_cast<semantic::SVConstraintBlockSymbolOp>(symbol->second)
          : semantic::SVConstraintBlockSymbolOp{};
  auto owner =
      constraint
          ? dyn_cast_or_null<semantic::SVClassTypeOp>(constraint->getParentOp())
          : semantic::SVClassTypeOp{};
  if (!constraint || !owner)
    return false;

  SmallVector<semantic::SVClassTypeOp> hierarchy;
  if (failed(collectClassHierarchy(owner, hierarchy, "constraint_mode"))) {
    invalid = true;
    return true;
  }
  SmallVector<EffectiveConstraintGroup> groups;
  collectEffectiveConstraints(hierarchy, groups);
  if (groups.size() > 64) {
    emitError(getSemanticLocation(call))
        << "constraint_mode exceeds the 64-block executable boundary";
    invalid = true;
    return true;
  }

  std::optional<StringRef> targetName = constraint.getName();
  if (targetName && canDisable(call)) {
    modeControlledClassBlocks[owner].insert(*targetName);
    for (semantic::SVClassTypeOp ancestor : hierarchy)
      modeControlledAncestorBlocks[ancestor].insert(*targetName);
  }
  std::optional<unsigned> constraintIndex;
  for (auto [index, group] : llvm::enumerate(groups)) {
    bool matches = llvm::is_contained(group, constraint);
    if (!matches && targetName && !group.empty())
      matches = group.front().getName() == targetName;
    if (matches) {
      constraintIndex = index;
      break;
    }
  }
  if (!constraintIndex) {
    emitError(getSemanticLocation(call))
        << "constraint_mode cannot resolve its effective constraint block";
    invalid = true;
    return true;
  }
  sim::mark<sim::metadata::ConstraintMode>(call);
  sim::set<sim::metadata::ConstraintModeBlock>(
      call, builder.getI32IntegerAttr(*constraintIndex));
  FailureOr<SmallVector<int64_t>> staticStorages =
      collectStaticConstraintStorages(groups, getSemanticLocation(call));
  if (failed(staticStorages)) {
    invalid = true;
    return true;
  }
  if ((*staticStorages)[*constraintIndex] >= 0)
    sim::set<sim::metadata::ConstraintModeStaticStorage>(
        call, builder.getI64IntegerAttr((*staticStorages)[*constraintIndex]));
  return true;
}

bool DesignPreparation::freezeObjectRandomDispatch(
    semantic::SVCallExpressionOp call) {
  StringRef name = call.getCalleeName();
  if (name != "get_randstate" && name != "set_randstate" && name != "srandom")
    return false;
  if (sim::has<sim::metadata::ObjectRandomDispatchClasses>(call))
    return true;
  SmallVector<Operation *> children = getChildren(call);
  if (children.empty())
    return false;
  auto typeAttr = children.front()->getAttrOfType<TypeAttr>("semantic_type");
  auto receiverType =
      typeAttr ? dyn_cast<semantic::ClassHandleType>(typeAttr.getValue())
               : semantic::ClassHandleType{};
  if (!receiverType)
    return false;
  auto foundClass =
      semanticClasses.find(receiverType.getClassName().getLeafReference());
  if (foundClass == semanticClasses.end() ||
      !foundClass->second.getIsInterface())
    return false;

  FailureOr<SmallVector<CompatibleConcreteClass>> compatible =
      getCompatibleConcreteClasses(foundClass->second,
                                   "object random-stream dispatch");
  if (failed(compatible)) {
    invalid = true;
    return true;
  }
  llvm::sort(*compatible, [&](const CompatibleConcreteClass &lhs,
                              const CompatibleConcreteClass &rhs) {
    if (lhs.depth != rhs.depth)
      return lhs.depth > rhs.depth;
    return classSymbols.lookup(lhs.classType).getValue() <
           classSymbols.lookup(rhs.classType).getValue();
  });
  SmallVector<Attribute> classes;
  for (const CompatibleConcreteClass &entry : *compatible)
    classes.push_back(FlatSymbolRefAttr::get(
        context, classSymbols.lookup(entry.classType).getValue()));
  sim::set<sim::metadata::ObjectRandomDispatchClasses>(
      call, builder.getArrayAttr(classes));
  return true;
}

} // namespace talos::simlowering
