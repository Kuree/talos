//===- LowerUnitRandomizeProperties.cpp - randomize() random properties ---===//
//
// What one randomize() call randomizes and how it reaches it: the randomize
// hooks and random properties of the receiver with their loads and stores, the
// random state, the nested random objects and the constraints of null ones,
// the constraint modes, and the runtime element plans.
//
//===----------------------------------------------------------------------===//

#include "RandomizeLowering.h"

#include "LowerUnit.h"
#include "PrepareRandomFunctions.h"

#include "talos/Dialect/ForeachLoopMetadata.h"
#include "talos/Solver/ConstraintSolver.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/ScopeExit.h"
#include "llvm/ADT/SmallBitVector.h"
#include "llvm/ADT/StringSet.h"

#include <optional>

using namespace mlir;

namespace talos::simlowering {
// Calls a pre_randomize() or post_randomize() method of `object`.
LogicalResult RandomizeLowering::callHook(sim::RandomizeHookAttr hook,
                                          Value object) {
  if (!hook)
    return success();
  Type ownerType =
      sim::ClassHandleType::get(function.getContext(), hook.getOwner());
  Value hookReceiver = object;
  if (hookReceiver.getType() != ownerType)
    hookReceiver =
        sim::SimClassCastOp::create(builder, location, ownerType, hookReceiver);
  llvm::StringSet<> readCaptures;
  if (ArrayAttr reads = hook.getReads();
      reads && unit.calleeBodyReadsAreSensitive())
    for (auto read : reads.getAsRange<StringAttr>())
      readCaptures.insert(read.getValue());
  for (const auto &read : readCaptures) {
    Value capture = values.lookup(read.getKey());
    if (!capture)
      capture = lvalues.lookup(read.getKey());
    if (capture)
      unit.recordSensitivity(capture);
  }
  SmallVector<Value> arguments;
  if (ArrayAttr captures = hook.getCaptures())
    for (auto path : captures.getAsRange<StringAttr>()) {
      Value capture = values.lookup(path.getValue());
      if (!capture) {
        emitError(location)
            << "randomization hook capture has no local binding: "
            << path.getValue();
        return failure();
      }
      arguments.push_back(capture);
    }
  sim::SimClassDirectCallOp::create(builder, location, TypeRange{},
                                    hook.getCallee(), hookReceiver, arguments);
  return unit.emitTerminationPoll(location);
}

RandomizeLowering::CapturedLValue
RandomizeLowering::captureProperty(const Property &property) {
  CapturedLValue destination;
  destination.semanticNode = op;
  destination.type =
      property.storagePath ? property.storageType : property.type;
  destination.reference = property.reference;
  if (property.storagePath)
    for (int64_t ordinal : property.storagePath.asArrayRef()) {
      CapturedLValue member;
      member.kind = CapturedLValue::Kind::AggregateElement;
      member.semanticNode = op;
      member.type = sim::getAggregateElementType(destination.type, ordinal);
      member.ordinal = ordinal;
      member.children.push_back(std::move(destination));
      destination = std::move(member);
    }
  return destination;
}

FailureOr<Value> RandomizeLowering::loadProperty(const Property &property) {
  return unit.loadCapturedLValue(captureProperty(property), location);
}

FailureOr<Value>
RandomizeLowering::loadContainerProperty(const Property &property) {
  return property.storagePath
             ? loadProperty(property)
             : unit.loadReference(property.reference, location);
}

LogicalResult RandomizeLowering::storeProperty(const Property &property,
                                               Value value) {
  auto destination = captureProperty(property);
  return unit.writeCapturedLValue(destination, value, property.isSigned, false,
                                  location);
}

LogicalResult RandomizeLowering::parseNestedObjectPath(
    ArrayAttr pathAttr, SmallVectorImpl<ObjectPathElement> &path) {
  if (!pathAttr)
    return success();
  for (auto step : pathAttr.getAsRange<sim::RandomObjectStepAttr>()) {
    sim::ClassHandleType concreteType = step.getConcrete();
    std::optional<uint32_t> modeIndex = step.getModeIndex();
    if (!concreteType || !modeIndex) {
      emitError(location) << "nested random-object path is malformed";
      return failure();
    }
    auto declaration = unit.lookupNearestSymbolFrom<sim::SimClassDeclOp>(
        function, concreteType.getClassName());
    while (declaration &&
           !sim::has<sim::metadata::RandomModeField>(declaration)) {
      if (!declaration.getBaseAttr())
        break;
      declaration = unit.lookupNearestSymbolFrom<sim::SimClassDeclOp>(
          function, declaration.getBaseAttr());
    }
    auto modeField = declaration
                         ? sim::get<sim::metadata::RandomModeField>(declaration)
                         : FlatSymbolRefAttr{};
    if (!modeField) {
      emitError(location) << "nested random-object path has no rand_mode field";
      return failure();
    }
    path.push_back({RandomObjectSlot(step), concreteType, step.getStorage(),
                    *modeIndex, modeField});
  }
  return success();
}

Type RandomizeLowering::containerOwnerType(const ContainerProperty &property) {
  return property.nestedObjectPath.empty()
             ? property.nestedObjectType
             : property.nestedObjectPath.back().concreteType;
}

LogicalResult RandomizeLowering::planProperties() {
  if (failed(callHook(sim::get<sim::metadata::RandomPreHook>(op), receiver)))
    return failure();

  uint64_t plannedWidth = 0;
  i64 = builder.getI64Type();
  for (auto property : properties.getAsRange<sim::RandomPropertyAttr>()) {
    FlatSymbolRefAttr field = property.getField();
    StringAttr referencePath = property.getPath();
    sim::RandomContainerSizeAttr containerSize = property.getContainerSize();
    bool isContainerSize = static_cast<bool>(containerSize);
    sim::RandomContainerElementsAttr containerElements =
        property.getContainerElements();
    sim::RandomNestedObjectAttr nested = property.getNested();
    bool isNestedObject = static_cast<bool>(nested);
    RandomObjectSlot nestedObjectSlot =
        nested ? RandomObjectSlot(nested) : RandomObjectSlot{};
    uint64_t width = property.getWidth();
    if (width > UINT32_MAX - plannedWidth) {
      emitError(location)
          << "randomize property plan exceeds its 32-bit bit-offset space";
      return failure();
    }
    Type type = property.getType();
    std::optional<unsigned> typeWidth = getRandomPropertyWidth(type);
    if (!typeWidth || *typeWidth != width) {
      emitError(location) << "randomize property type width is inconsistent";
      return failure();
    }
    sim::RandomMemberStorageAttr member = property.getMember();
    DenseI64ArrayAttr storagePath =
        member ? member.getPath() : DenseI64ArrayAttr{};
    Type storageType = member ? member.getType() : Type{};
    if (member) {
      Type selected = storageType;
      for (int64_t ordinal : storagePath.asArrayRef()) {
        auto structure = dyn_cast<sim::UnpackedStructType>(selected);
        if (!structure || ordinal < 0 ||
            static_cast<uint64_t>(ordinal) >=
                sim::getAggregateNumElements(selected)) {
          emitError(location) << "random structure member path is malformed";
          return failure();
        }
        selected = sim::getAggregateElementType(selected, ordinal);
      }
      Type selectedTarget = isContainerSize     ? containerSize.getType()
                            : containerElements ? containerElements.getType()
                                                : type;
      if (selected != selectedTarget) {
        emitError(location)
            << "random structure member path type is inconsistent";
        return failure();
      }
    }
    Value reference;
    Value nestedObjectReference;
    FlatSymbolRefAttr nestedModeField;
    if (isNestedObject) {
      nestedObjectReference = unit.randomObjectReference(
          receiver, nestedObjectSlot, nested.getStorage(), location);
      auto nestedDeclaration =
          unit.lookupNearestSymbolFrom<sim::SimClassDeclOp>(
              function, nested.getConcrete().getClassName());
      while (nestedDeclaration &&
             !sim::has<sim::metadata::RandomModeField>(nestedDeclaration)) {
        if (!nestedDeclaration.getBaseAttr())
          break;
        nestedDeclaration = unit.lookupNearestSymbolFrom<sim::SimClassDeclOp>(
            function, nestedDeclaration.getBaseAttr());
      }
      nestedModeField =
          nestedDeclaration
              ? sim::get<sim::metadata::RandomModeField>(nestedDeclaration)
              : FlatSymbolRefAttr{};
      if (!nestedModeField) {
        emitError(location) << "nested rand object has no rand_mode field";
        return failure();
      }
    } else if (field) {
      // Scope randomization keeps the process stream even when one of the
      // variables is a field of the enclosing this (lrm-2023.txt:36569–36582).
      Value owner = scopeRandomize ? thisObject : receiver;
      auto ownerType = owner ? dyn_cast<sim::ClassHandleType>(owner.getType())
                             : sim::ClassHandleType{};
      if (!ownerType) {
        emitError(location) << "randomized class field has no owning object";
        return failure();
      }
      Type referencedType = storagePath         ? storageType
                            : isContainerSize   ? containerSize.getType()
                            : containerElements ? containerElements.getType()
                                                : type;
      Type referenceType = sim::ManagedRefType::get(
          function.getContext(), referencedType, ownerType.getClassName());
      reference = sim::SimClassFieldRefOp::create(builder, location,
                                                  referenceType, owner, field);
    } else {
      reference = elementBindings ? elementBindings->destination
                                  : lvalues.lookup(referencePath.getValue());
      Type referencedType = storagePath         ? storageType
                            : isContainerSize   ? containerSize.getType()
                            : containerElements ? containerElements.getType()
                                                : type;
      if (!reference ||
          unit.getReferenceElementType(reference) != referencedType) {
        emitError(location)
            << "static random property has no typed unit-local reference: "
            << referencePath.getValue();
        return failure();
      }
    }
    std::optional<uint64_t> randomModeStorage = property.getModeStorage();
    if (randomModeStorage && *randomModeStorage > INT64_MAX) {
      emitError(location) << "static random property mode is malformed";
      return failure();
    }
    FlatSymbolRefAttr elementModeField = property.getElementModeField();
    std::optional<uint64_t> elementModeStorage =
        property.getElementModeStorage();
    std::optional<uint32_t> elementWidth = property.getElementWidth();
    Value elementModeReference;
    FlatSymbolRefAttr nestedElementModeField;
    if (elementWidth) {
      auto layout = getFixedRandomArrayLayout(type);
      if (!layout || *elementWidth != layout->elementWidth ||
          (elementModeStorage && *elementModeStorage > INT64_MAX)) {
        emitError(location) << "randomize array element modes are malformed";
        return failure();
      }
      if (isNestedObject) {
        nestedElementModeField = elementModeField;
      } else if (!sim::has<sim::metadata::RandomizeExplicitProperties>(op)) {
        Type bitmapType = builder.getIntegerType(layout->elementCount);
        if (elementModeField)
          elementModeReference = sim::SimClassFieldRefOp::create(
              builder, location,
              sim::ManagedRefType::get(function.getContext(), bitmapType,
                                       objectType.getClassName()),
              receiver, elementModeField);
        else
          elementModeReference = unit.staticRandomizationMode(
              *elementModeStorage, bitmapType, location);
      }
    }
    if (referencePath && !elementBindings &&
        !sim::has<sim::metadata::RandomizeExplicitProperties>(op) &&
        !randomModeStorage) {
      emitError(location)
          << "ordinary static random property has no shared rand_mode state";
      return failure();
    }
    Value randcKeyReference;
    Value randcPositionReference;
    Value randcDomainReference;
    if (property.getIsRandC()) {
      auto cyclicWidth = sim::getPackedWidth(type);
      if (auto layout = getFixedRandomArrayLayout(type))
        cyclicWidth = layout->elementWidth;
      Type wordState = getRandomCyclicStateType(type, i64);
      Type domainState = getRandomCyclicStateType(
          type, sim::StringType::get(function.getContext()));
      sim::RandomCycleStateAttr cycle = property.getCycle();
      if (!cyclicWidth || *cyclicWidth > 32 || !cycle) {
        emitError(location) << "randc property plan is malformed";
        return failure();
      }
      if (cycle.isInstanceState()) {
        auto keyField = cast<FlatSymbolRefAttr>(cycle.getKey());
        auto positionField = cast<FlatSymbolRefAttr>(cycle.getPosition());
        auto domainField = cast<FlatSymbolRefAttr>(cycle.getDomain());
        Type stateReferenceType = sim::ManagedRefType::get(
            function.getContext(), wordState, objectType.getClassName());
        randcKeyReference = sim::SimClassFieldRefOp::create(
            builder, location, stateReferenceType, receiver, keyField);
        randcPositionReference = sim::SimClassFieldRefOp::create(
            builder, location, stateReferenceType, receiver, positionField);
        randcDomainReference = sim::SimClassFieldRefOp::create(
            builder, location,
            sim::ManagedRefType::get(function.getContext(), domainState,
                                     objectType.getClassName()),
            receiver, domainField);
      } else {
        randcKeyReference =
            lvalues.lookup(cast<StringAttr>(cycle.getKey()).getValue());
        randcPositionReference =
            lvalues.lookup(cast<StringAttr>(cycle.getPosition()).getValue());
        randcDomainReference =
            lvalues.lookup(cast<StringAttr>(cycle.getDomain()).getValue());
        if (!randcKeyReference || !randcPositionReference ||
            !randcDomainReference ||
            unit.getReferenceElementType(randcKeyReference) != wordState ||
            unit.getReferenceElementType(randcPositionReference) != wordState ||
            unit.getReferenceElementType(randcDomainReference) != domainState) {
          emitError(location)
              << "static randc state has no typed unit-local references";
          return failure();
        }
      }
    }
    SmallVector<PropertyDomain> propertyDomains;
    if (ArrayAttr domains = property.getDomains()) {
      llvm::SmallBitVector coveredBits(width);
      for (auto domain : domains.getAsRange<sim::RandomDomainAttr>()) {
        uint64_t domainOffset = domain.getOffset();
        uint64_t domainWidth = domain.getWidth();
        if (domainOffset > width || domainWidth > width - domainOffset) {
          emitError(location) << "randomize property domain is out of range";
          return failure();
        }
        // Domain ranges are disjoint. Visit each covered bit once rather than
        // rebuilding an aggregate-width mask for every array leaf.
        for (uint64_t bit = domainOffset; bit != domainOffset + domainWidth;
             ++bit) {
          if (coveredBits.test(bit)) {
            emitError(location) << "randomize property domains overlap";
            return failure();
          }
          coveredBits.set(bit);
        }
        PropertyDomain propertyDomain{static_cast<uint32_t>(domainOffset),
                                      static_cast<unsigned>(domainWidth),
                                      {},
                                      0};
        SmallVector<solver::RandomDomainPattern> overlapPatterns;
        APInt cardinality(domainWidth + 1, 0);
        for (auto pattern :
             domain.getPatterns().getAsRange<sim::RandomPatternAttr>()) {
          IntegerAttr maskAttr = pattern.getMask();
          IntegerAttr valueAttr = pattern.getValue();
          if (maskAttr.getValue().getActiveBits() > domainWidth ||
              valueAttr.getValue().getActiveBits() > domainWidth) {
            emitError(location)
                << "randomize property domain pattern is malformed";
            return failure();
          }
          APInt patternMask = maskAttr.getValue().zextOrTrunc(domainWidth);
          APInt patternValue = valueAttr.getValue().zextOrTrunc(domainWidth);
          if (!(patternValue & ~patternMask).isZero()) {
            emitError(location)
                << "randomize property domain pattern is inconsistent";
            return failure();
          }
          overlapPatterns.push_back({patternMask, patternValue});
          APInt freeMask = ~patternMask;
          unsigned freeBits = freeMask.popcount();
          cardinality += APInt::getOneBitSet(domainWidth + 1, freeBits);
          uint64_t patternCardinality =
              freeBits >= 64 ? 0 : uint64_t{1} << freeBits;
          propertyDomain.patterns.push_back(
              {patternMask, patternValue, freeMask, patternCardinality});
        }
        solver::Satisfiability overlap =
            solver::checkRandomDomainOverlap(overlapPatterns);
        if (overlap != solver::Satisfiability::Unsatisfiable) {
          emitError(location)
              << (overlap == solver::Satisfiability::Satisfiable
                      ? "randomize property domain patterns overlap"
                      : "could not prove disjoint randomize property domain "
                        "patterns within compiler solver resources");
          return failure();
        }
        if (cardinality == APInt::getOneBitSet(domainWidth + 1, domainWidth))
          continue;
        // Generated-code radix paths use a 64-bit count even when the encoded
        // value is wider. Larger counts use the compiler-generated sampler.
        propertyDomain.cardinality =
            cardinality.getActiveBits() <= 64 ? cardinality.getZExtValue() : 0;
        propertyDomains.push_back(std::move(propertyDomain));
      }
    }
    SmallVector<ObjectPathElement> nestedObjectPath;
    if (failed(parseNestedObjectPath(nested ? nested.getPath() : ArrayAttr{},
                                     nestedObjectPath)))
      return failure();
    planned.push_back(
        {field,
         type,
         static_cast<unsigned>(width),
         property.getModeIndex(),
         isContainerSize,
         containerSize ? containerSize.getType() : Type{},
         containerSize ? containerSize.getSizeConstraintMask() : 0,
         containerSize && containerSize.getUnconditional(),
         nestedObjectReference,
         nested ? Type(nested.getConcrete()) : Type{},
         field,
         nested ? nested.getOuterModeIndex() : 0,
         nestedModeField,
         property.getIsSigned(),
         reference,
         property.getIsRandC(),
         randcKeyReference,
         randcPositionReference,
         {},
         {},
         randomModeStorage,
         std::move(propertyDomains),
         std::move(nestedObjectPath),
         nestedObjectSlot,
         {}});
    if (nested)
      planned.back().nestedStorageType = nested.getStorage();
    planned.back().elementModeReference = elementModeReference;
    planned.back().nestedElementModeField = nestedElementModeField;
    planned.back().randcDomainReference = randcDomainReference;
    planned.back().storagePath = storagePath;
    planned.back().storageType = storageType;
    planned.back().parentModeMask = member ? member.getParentModeMask() : 0;
    planned.back().staticModeMask =
        member ? member.getStaticModeMask() : UINT64_MAX;
    planned.back().elementWidth = elementWidth.value_or(0);
    if (containerElements) {
      if (containerElements.getSizeProperty() >= planned.size() - 1 ||
          !planned[containerElements.getSizeProperty()].isContainerSize ||
          planned[containerElements.getSizeProperty()].containerType !=
              containerElements.getType()) {
        emitError(location)
            << "random container elements have no preceding size property";
        return failure();
      }
      planned.back().isContainerElements = true;
      planned.back().sizePropertyIndex = containerElements.getSizeProperty();
      planned.back().containerType = containerElements.getType();
    }
    plannedWidth += width;
  }
  if (plannedWidth != totalWidth) {
    emitError(location) << "randomize property plan width is inconsistent";
    return failure();
  }
  hasRealProperties = llvm::any_of(planned, [](const Property &property) {
    return static_cast<bool>(getRandomRealElementType(property.type));
  });
#ifndef TALOS_ENABLE_Z3
  if (hasRealProperties) {
    emitError(location) << "IEEE real randomization requires compiler Z3 plans";
    return failure();
  }
#endif
  for (auto property :
       containerProperties.getAsRange<sim::RandomContainerAttr>()) {
    FlatSymbolRefAttr field = property.getField();
    sim::RandomNestedObjectAttr nested = property.getNested();
    RandomObjectSlot nestedObjectSlot =
        nested ? RandomObjectSlot(nested) : RandomObjectSlot{};
    bool inertClassHandles = property.getInertClassHandles();
    bool isNestedObject = static_cast<bool>(nested);
    Type containerElementType;
    if (auto array = dyn_cast<sim::DynamicArrayType>(property.getType()))
      containerElementType = array.getElementType();
    else if (auto queue = dyn_cast<sim::QueueType>(property.getType()))
      containerElementType = queue.getElementType();
    else if (auto assoc = dyn_cast<sim::AssocArrayType>(property.getType()))
      containerElementType = assoc.getElementType();
    uint64_t elementWidth = property.getElementWidth();
    Type elementType = property.getElementType();
    if (!containerElementType || containerElementType != elementType ||
        ((!inertClassHandles &&
          sim::getPackedWidth(elementType) != elementWidth) ||
         (inertClassHandles && !isa<sim::ClassHandleType>(elementType)))) {
      emitError(location) << "random dynamic-container type is inconsistent";
      return failure();
    }
    Value reference;
    Value nestedObjectReference;
    FlatSymbolRefAttr nestedModeField;
    if (isNestedObject) {
      nestedObjectReference = unit.randomObjectReference(
          receiver, nestedObjectSlot, nested.getStorage(), location);
      auto nestedDeclaration =
          unit.lookupNearestSymbolFrom<sim::SimClassDeclOp>(
              function, nested.getConcrete().getClassName());
      while (nestedDeclaration &&
             !sim::has<sim::metadata::RandomModeField>(nestedDeclaration)) {
        if (!nestedDeclaration.getBaseAttr())
          break;
        nestedDeclaration = unit.lookupNearestSymbolFrom<sim::SimClassDeclOp>(
            function, nestedDeclaration.getBaseAttr());
      }
      nestedModeField =
          nestedDeclaration
              ? sim::get<sim::metadata::RandomModeField>(nestedDeclaration)
              : FlatSymbolRefAttr{};
      if (!nestedModeField) {
        emitError(location) << "nested rand object has no rand_mode field";
        return failure();
      }
    } else {
      Type referenceType = sim::ManagedRefType::get(
          function.getContext(), property.getType(), objectType.getClassName());
      reference = sim::SimClassFieldRefOp::create(
          builder, location, referenceType, receiver, field);
    }
    SmallVector<ObjectPathElement> nestedObjectPath;
    if (failed(parseNestedObjectPath(nested ? nested.getPath() : ArrayAttr{},
                                     nestedObjectPath)))
      return failure();
    plannedContainers.push_back(
        {property.getType(), elementType, static_cast<unsigned>(elementWidth),
         property.getModeIndex(), reference, nestedObjectReference,
         nested ? Type(nested.getConcrete()) : Type{}, field,
         nested ? nested.getOuterModeIndex() : 0, nestedModeField,
         std::move(nestedObjectPath), inertClassHandles, nestedObjectSlot});
  }
  // An unconstrained container member randomizes the elements of its
  // existing value (18.4, lrm-2023.txt:34401–34405). Its size property is
  // state when the plan carries no size constraint or element shadow.
  for (auto [index, property] : llvm::enumerate(planned)) {
    if (!property.storagePath || !property.isContainerSize ||
        property.hasUnconditionalSizeConstraint ||
        property.sizeConstraintMask ||
        llvm::any_of(planned, [&, &index = index](const Property &elements) {
          return elements.isContainerElements &&
                 elements.sizePropertyIndex == index;
        }))
      continue;
    Type elementType =
        TypeSwitch<Type, Type>(property.containerType)
            .Case<sim::DynamicArrayType, sim::QueueType>(
                [](auto container) { return container.getElementType(); });
    auto width = sim::getPackedWidth(elementType);
    if (!width)
      return emitError(location) << "random dynamic structure member must have "
                                    "packed integral elements";
    plannedContainers.push_back({property.containerType,
                                 elementType,
                                 *width,
                                 property.modeIndex,
                                 property.reference,
                                 {},
                                 {},
                                 {},
                                 0,
                                 {},
                                 {},
                                 false,
                                 {},
                                 static_cast<unsigned>(index)});
  }
  containerNeedsIdentity = SmallVector<bool>(plannedContainers.size(), false);
  auto sameContainerOccurrence = [](const ContainerProperty &left,
                                    const ContainerProperty &right) {
    if (left.nestedObjectSlot != right.nestedObjectSlot ||
        left.nestedObjectPath.size() != right.nestedObjectPath.size())
      return false;
    return llvm::equal(left.nestedObjectPath, right.nestedObjectPath,
                       [](const ObjectPathElement &leftElement,
                          const ObjectPathElement &rightElement) {
                         return leftElement.slot == rightElement.slot;
                       });
  };
  for (auto [leftIndex, left] : llvm::enumerate(plannedContainers)) {
    if (!left.nestedObjectReference)
      continue;
    for (auto [relativeRightIndex, right] : llvm::enumerate(
             ArrayRef(plannedContainers).drop_front(leftIndex + 1))) {
      unsigned rightIndex = leftIndex + 1 + relativeRightIndex;
      if (!right.nestedObjectReference ||
          left.nestedField != right.nestedField ||
          containerOwnerType(left) != containerOwnerType(right) ||
          sameContainerOccurrence(left, right))
        continue;
      containerNeedsIdentity[leftIndex] = true;
      containerNeedsIdentity[rightIndex] = true;
    }
  }
  hasRandC = llvm::any_of(
      planned, [](const Property &property) { return property.isRandC; });
  for (auto [index, child] : llvm::enumerate(children))
    if (!isReceiverChild(index))
      child->walk([&](semantic::SVForeachConstraintOp) {
        hasRuntimeForeachConstraint = true;
      });
#ifdef TALOS_ENABLE_Z3
  useCyclicPlan = !checkerOnly && hasRandC && !hasRuntimeForeachConstraint;
#endif
  if (!checkerOnly && !useCyclicPlan &&
      llvm::any_of(planned, [](const Property &property) {
        return property.isRandC && isa<sim::UnpackedArrayType>(property.type);
      })) {
    emitError(location) << "randc arrays require compiler sampling plans "
                           "without runtime foreach constraints";
    return failure();
  }

  if (elementBindings) {
    stateReference = elementBindings->stateReference;
    state =
        sim::SimManagedLoadOp::create(builder, location, i64, stateReference);
    increment = elementBindings->increment;
    mode = elementBindings->propertyMode;
    constraintMode = elementBindings->constraintMode;
  } else if (scopeRandomize) {
    // IEEE 1800-2017 18.12 and 18.14: scope randomization belongs to the
    // calling process's random stream, the same stream used by $urandom and
    // process random-state methods. Keep the opaque increment unchanged while
    // the generated solver advances and commits the state word.
    randomContext = function.getBody().front().getArgument(0);
    auto randomState =
        sim::SimRandomStateOp::create(builder, location, randomContext);
    state = randomState.getState();
    increment = randomState.getIncrement();
    mode = arith::ConstantOp::create(builder, location, i64,
                                     builder.getI64IntegerAttr(0));
    constraintMode = arith::ConstantOp::create(builder, location, i64,
                                               builder.getI64IntegerAttr(0));
  }
  return success();
}

Value RandomizeLowering::loadRandomState() {
  if (scopeRandomize && !elementBindings)
    return sim::SimRandomStateOp::create(builder, location, randomContext)
        .getState();
  return sim::SimManagedLoadOp::create(builder, location, i64, stateReference);
}

void RandomizeLowering::storeRandomState(Value nextState) {
  if (scopeRandomize && !elementBindings) {
    sim::SimRandomSetStateOp::create(builder, location, randomContext,
                                     nextState, increment);
    return;
  }
  sim::SimManagedStoreOp::create(builder, location, nextState, stateReference);
}

Value RandomizeLowering::constant64(uint64_t value) {
  return arith::ConstantOp::create(
      builder, location, i64, builder.getIntegerAttr(i64, APInt(64, value)));
}

Value RandomizeLowering::constantLike(Value exemplar, uint64_t value) {
  auto type = cast<IntegerType>(exemplar.getType());
  return arith::ConstantOp::create(
      builder, location, type,
      builder.getIntegerAttr(type, APInt(type.getWidth(), value)));
}

LogicalResult RandomizeLowering::checkNestedSelections() {
  auto plans = sim::get<sim::metadata::RandomizeNestedPlans>(op);
  if (!plans ||
      llvm::none_of(nestedHooks.getAsRange<sim::RandomNestedHooksAttr>(),
                    [](sim::RandomNestedHooksAttr hooks) {
                      return static_cast<bool>(hooks.getPre());
                    }))
    return success();
  Value unchanged = arith::ConstantOp::create(
      builder, location, builder.getI1Type(), builder.getBoolAttr(true));
  auto isInstance = [&](Value object, FlatSymbolRefAttr classSymbol) -> Value {
    return sim::SimClassIsInstanceOp::create(builder, location, object,
                                             classSymbol);
  };
  for (auto plan : plans.getAsRange<sim::RandomNestedSelectionAttr>()) {
    // The dispatch chose the plan of the first class that the object is an
    // instance of, or the last plan for null and every other object.
    ArrayAttr steps = plan.getSteps();
    if (!steps || steps.empty()) {
      emitError(location) << "nested randomize selection has no object path";
      return failure();
    }
    auto falseValue = arith::ConstantOp::create(
        builder, location, builder.getI1Type(), builder.getBoolAttr(false));
    Block *merge = unit.addBlock();
    Value matches = merge->addArgument(builder.getI1Type(), location);
    Value object = receiver;
    for (auto step : steps.getAsRange<sim::RandomObjectStepAttr>()) {
      FailureOr<Value> loaded = unit.loadRandomObject(
          object, RandomObjectSlot(step), step.getStorage(), location);
      if (failed(loaded))
        return failure();
      object = *loaded;
      Value isNull = sim::SimManagedIsNullOp::create(
          builder, location, builder.getI1Type(), object);
      Value nullMatches =
          arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                    builder.getBoolAttr(!plan.getTarget()));
      Block *present = unit.addBlock();
      cf::CondBranchOp::create(builder, location, isNull, merge,
                               ValueRange{nullMatches}, present, ValueRange{});
      unit.setCurrent(present);
      sim::ClassHandleType concrete = step.getConcrete();
      if (!concrete || object.getType() == concrete)
        continue;
      // The selection of this object is checked on its own.
      Block *castBlock = unit.addBlock();
      cf::CondBranchOp::create(
          builder, location,
          isInstance(object, cast<FlatSymbolRefAttr>(concrete.getClassName())),
          castBlock, ValueRange{}, merge, ValueRange{falseValue});
      unit.setCurrent(castBlock);
      object = sim::SimClassCastOp::create(builder, location, concrete, object);
    }
    Value selected = falseValue;
    if (ArrayAttr others = plan.getOthers())
      for (auto other : others.getAsRange<FlatSymbolRefAttr>())
        selected = arith::OrIOp::create(builder, location, selected,
                                        isInstance(object, other));
    selected = arith::XOrIOp::create(
        builder, location, selected,
        arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                  builder.getBoolAttr(true)));
    if (plan.getTarget())
      selected = arith::AndIOp::create(builder, location, selected,
                                       isInstance(object, plan.getTarget()));
    cf::BranchOp::create(builder, location, merge, ValueRange{selected});
    unit.setCurrent(merge);
    unchanged = arith::AndIOp::create(builder, location, unchanged, matches);
  }
  Block *changedBlock = unit.addBlock();
  Block *continueBlock = unit.addBlock();
  cf::CondBranchOp::create(builder, location, unchanged, continueBlock,
                           ValueRange{}, changedBlock, ValueRange{});
  unit.setCurrent(changedBlock);
  if (failed(unit.emitRuntimeFatal(
          location, "pre_randomize() of a contained random object changed the "
                    "class of a random object of the same randomize() call")))
    return failure();
  unit.setCurrent(continueBlock);
  return success();
}

FailureOr<std::pair<Value, Value>>
RandomizeLowering::loadNestedRoot(RandomObjectSlot slot, Type storage) {
  auto &root = nestedRoots[{slot.field, slot.element}];
  if (!root.first) {
    auto object = unit.loadRandomObject(receiver, slot, storage, location);
    if (failed(object))
      return failure();
    Value absent = sim::SimManagedIsNullOp::create(
        builder, location, builder.getI1Type(), *object);
    root = {*object, absent};
  }
  return root;
}

LogicalResult RandomizeLowering::planNestedObjects() {
  Value incrementReference, modeReference, constraintModeReference;
  if (!scopeRandomize && !elementBindings) {
    sim::SimClassDeclOp declaration =
        unit.lookupNearestSymbolFrom<sim::SimClassDeclOp>(
            function, objectType.getClassName());
    while (declaration &&
           !sim::has<sim::metadata::RandomStateField>(declaration)) {
      if (!declaration.getBaseAttr())
        break;
      declaration = unit.lookupNearestSymbolFrom<sim::SimClassDeclOp>(
          function, declaration.getBaseAttr());
    }
    auto stateField =
        declaration ? sim::get<sim::metadata::RandomStateField>(declaration)
                    : FlatSymbolRefAttr{};
    auto incrementField =
        declaration ? sim::get<sim::metadata::RandomIncrementField>(declaration)
                    : FlatSymbolRefAttr{};
    auto modeField = declaration
                         ? sim::get<sim::metadata::RandomModeField>(declaration)
                         : FlatSymbolRefAttr{};
    auto constraintModeField =
        declaration ? sim::get<sim::metadata::ConstraintModeField>(declaration)
                    : FlatSymbolRefAttr{};
    if (!declaration || !stateField || !incrementField || !modeField ||
        !constraintModeField) {
      emitError(location)
          << "randomize receiver has no object-local stream or mode state";
      return failure();
    }
    Type randomReferenceType = sim::ManagedRefType::get(
        function.getContext(), i64, objectType.getClassName());
    stateReference = sim::SimClassFieldRefOp::create(
        builder, location, randomReferenceType, receiver, stateField);
    incrementReference = sim::SimClassFieldRefOp::create(
        builder, location, randomReferenceType, receiver, incrementField);
    modeReference = sim::SimClassFieldRefOp::create(
        builder, location, randomReferenceType, receiver, modeField);
    constraintModeReference = sim::SimClassFieldRefOp::create(
        builder, location, randomReferenceType, receiver, constraintModeField);
    mode = unit.loadRandomizationMode(modeReference, location);
  }

  for (auto guard :
       recursiveAliasGuards.getAsRange<sim::RandomAliasGuardAttr>()) {
    sim::RandomNestedObjectAttr nested = guard.getObject();
    sim::ClassHandleType rootConcreteType = nested.getConcrete();
    SmallVector<ObjectPathElement> path;
    if (failed(parseNestedObjectPath(nested.getPath(), path)))
      return failure();
    auto rootDeclaration = unit.lookupNearestSymbolFrom<sim::SimClassDeclOp>(
        function, rootConcreteType.getClassName());
    while (rootDeclaration &&
           !sim::has<sim::metadata::RandomModeField>(rootDeclaration)) {
      if (!rootDeclaration.getBaseAttr())
        break;
      rootDeclaration = unit.lookupNearestSymbolFrom<sim::SimClassDeclOp>(
          function, rootDeclaration.getBaseAttr());
    }
    auto rootModeField =
        rootDeclaration
            ? sim::get<sim::metadata::RandomModeField>(rootDeclaration)
            : FlatSymbolRefAttr{};
    if (!rootModeField) {
      emitError(location)
          << "recursive random-object root has no rand_mode field";
      return failure();
    }

    FailureOr<Value> loadedRoot = unit.loadRandomObject(
        receiver, RandomObjectSlot(nested), nested.getStorage(), location);
    if (failed(loadedRoot))
      return failure();
    Value rootNull = sim::SimManagedIsNullOp::create(
        builder, location, builder.getI1Type(), *loadedRoot);
    uint64_t outerModeIndex = nested.getOuterModeIndex();
    Value outerModeBit = arith::AndIOp::create(
        builder, location, mode, constant64(uint64_t{1} << outerModeIndex));
    Value outerEnabled =
        arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                              outerModeBit, constant64(0));
    Value rootNonNull = arith::XOrIOp::create(
        builder, location, rootNull,
        arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                  builder.getBoolAttr(true)));
    bool checksInactive = static_cast<bool>(guard.getInactive());
    Value rootActive = checksInactive
                           ? rootNonNull
                           : arith::AndIOp::create(builder, location,
                                                   outerEnabled, rootNonNull)
                                 .getResult();
    Block *continueBlock = unit.addBlock();
    Block *rootPresentBlock = unit.addBlock();
    cf::CondBranchOp::create(builder, location, rootActive, rootPresentBlock,
                             ValueRange{}, continueBlock, ValueRange{});
    unit.setCurrent(rootPresentBlock);

    Value currentObject = *loadedRoot;
    if (currentObject.getType() != rootConcreteType)
      currentObject = sim::SimClassCastOp::create(
          builder, location, rootConcreteType, currentObject);
    auto currentType = rootConcreteType;
    FlatSymbolRefAttr currentModeField = rootModeField;
    SmallVector<Value> activeObjects{currentObject};
    for (const ObjectPathElement &element : path) {
      Type modeReferenceType = sim::ManagedRefType::get(
          function.getContext(), i64, currentType.getClassName());
      Value currentModeReference =
          sim::SimClassFieldRefOp::create(builder, location, modeReferenceType,
                                          currentObject, currentModeField);
      Value currentMode =
          unit.loadRandomizationMode(currentModeReference, location);
      Value edgeModeBit =
          arith::AndIOp::create(builder, location, currentMode,
                                constant64(uint64_t{1} << element.modeIndex));
      Value edgeEnabled =
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                                edgeModeBit, constant64(0));
      FailureOr<Value> loadedEdge = unit.loadRandomObject(
          currentObject, element.slot, element.storageType, location);
      if (failed(loadedEdge))
        return failure();
      Value edgeNull = sim::SimManagedIsNullOp::create(
          builder, location, builder.getI1Type(), *loadedEdge);
      Value edgeNonNull = arith::XOrIOp::create(
          builder, location, edgeNull,
          arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                    builder.getBoolAttr(true)));
      Value edgeActive = checksInactive
                             ? edgeNonNull
                             : arith::AndIOp::create(builder, location,
                                                     edgeEnabled, edgeNonNull)
                                   .getResult();
      Block *edgePresentBlock = unit.addBlock();
      cf::CondBranchOp::create(builder, location, edgeActive, edgePresentBlock,
                               ValueRange{}, continueBlock, ValueRange{});
      unit.setCurrent(edgePresentBlock);
      currentObject = *loadedEdge;
      if (currentObject.getType() != element.concreteType)
        currentObject = sim::SimClassCastOp::create(
            builder, location, element.concreteType, currentObject);
      activeObjects.push_back(currentObject);
      currentType = cast<sim::ClassHandleType>(element.concreteType);
      currentModeField = element.modeField;
    }

    unsigned aliasDepth = guard.getAliasDepth();
    Value targetID =
        sim::SimClassIdOp::create(builder, location, activeObjects.back());
    Value ancestorID =
        sim::SimClassIdOp::create(builder, location, activeObjects[aliasDepth]);
    Value closesCycle = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, targetID, ancestorID);
    Block *unsupportedBlock = unit.addBlock();
    cf::CondBranchOp::create(builder, location, closesCycle, continueBlock,
                             ValueRange{}, unsupportedBlock, ValueRange{});
    unit.setCurrent(unsupportedBlock);
    if (failed(unit.emitRuntimeFatal(
            location,
            "randomize encountered a distinct object beyond the static "
            "recursive graph plan")))
      return failure();
    unit.setCurrent(continueBlock);
  }
  for (auto hooks : nestedHooks.getAsRange<sim::RandomNestedHooksAttr>()) {
    sim::RandomNestedObjectAttr nested = hooks.getObject();
    ArrayAttr pathAttr = nested.getPath();
    SmallVector<ObjectPathElement> path;
    if (failed(parseNestedObjectPath(pathAttr, path)))
      return failure();
    FailureOr<Value> loadedObject = unit.loadRandomObject(
        receiver, RandomObjectSlot(nested), nested.getStorage(), location);
    if (failed(loadedObject))
      return failure();
    Value object = *loadedObject;
    Value isNull = sim::SimManagedIsNullOp::create(builder, location,
                                                   builder.getI1Type(), object);
    uint64_t outerModeIndex = nested.getOuterModeIndex();
    Value outerModeBit = arith::AndIOp::create(
        builder, location, mode, constant64(uint64_t{1} << outerModeIndex));
    Value outerEnabled =
        arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                              outerModeBit, constant64(0));
    Value nonNull = arith::XOrIOp::create(
        builder, location, isNull,
        arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                  builder.getBoolAttr(true)));
    Value enabled =
        arith::AndIOp::create(builder, location, outerEnabled, nonNull);
    if (object.getType() != nested.getConcrete())
      object = sim::SimClassCastOp::create(builder, location,
                                           nested.getConcrete(), object);
    if (!path.empty()) {
      Type targetType = path.back().concreteType;
      Block *missingBlock = unit.addBlock();
      Block *rootPresentBlock = unit.addBlock();
      Block *pathMergeBlock = unit.addBlock();
      pathMergeBlock->addArgument(targetType, location);
      pathMergeBlock->addArgument(builder.getI1Type(), location);
      cf::CondBranchOp::create(builder, location, enabled, rootPresentBlock,
                               ValueRange{}, missingBlock, ValueRange{});

      unit.setCurrent(missingBlock);
      Value missingObject = createDefaultValue(builder, location, targetType);
      if (!missingObject)
        return failure();
      Value falseValue = arith::ConstantOp::create(
          builder, location, builder.getI1Type(), builder.getBoolAttr(false));
      cf::BranchOp::create(builder, location, pathMergeBlock,
                           ValueRange{missingObject, falseValue});

      unit.setCurrent(rootPresentBlock);
      auto currentType = nested.getConcrete();
      for (const ObjectPathElement &element : path) {
        sim::SimClassDeclOp currentDeclaration =
            unit.lookupNearestSymbolFrom<sim::SimClassDeclOp>(
                function, currentType.getClassName());
        while (currentDeclaration &&
               !sim::has<sim::metadata::RandomModeField>(currentDeclaration)) {
          if (!currentDeclaration.getBaseAttr())
            break;
          currentDeclaration =
              unit.lookupNearestSymbolFrom<sim::SimClassDeclOp>(
                  function, currentDeclaration.getBaseAttr());
        }
        auto currentModeField =
            currentDeclaration
                ? sim::get<sim::metadata::RandomModeField>(currentDeclaration)
                : FlatSymbolRefAttr{};
        if (!currentModeField) {
          emitError(location) << "nested hook path has no rand_mode field";
          return failure();
        }
        Type modeReferenceType = sim::ManagedRefType::get(
            function.getContext(), i64, currentType.getClassName());
        Value currentModeReference = sim::SimClassFieldRefOp::create(
            builder, location, modeReferenceType, object, currentModeField);
        Value currentMode =
            unit.loadRandomizationMode(currentModeReference, location);
        Value edgeModeBit =
            arith::AndIOp::create(builder, location, currentMode,
                                  constant64(uint64_t{1} << element.modeIndex));
        Value edgeEnabled =
            arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                                  edgeModeBit, constant64(0));
        FailureOr<Value> loadedEdge = unit.loadRandomObject(
            object, element.slot, element.storageType, location);
        if (failed(loadedEdge))
          return failure();
        Value edgeNull = sim::SimManagedIsNullOp::create(
            builder, location, builder.getI1Type(), *loadedEdge);
        Value edgeNonNull = arith::XOrIOp::create(
            builder, location, edgeNull,
            arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                      builder.getBoolAttr(true)));
        Value edgeActive =
            arith::AndIOp::create(builder, location, edgeEnabled, edgeNonNull);
        Block *edgePresentBlock = unit.addBlock();
        cf::CondBranchOp::create(builder, location, edgeActive,
                                 edgePresentBlock, ValueRange{}, missingBlock,
                                 ValueRange{});
        unit.setCurrent(edgePresentBlock);
        object = *loadedEdge;
        if (object.getType() != element.concreteType)
          object = sim::SimClassCastOp::create(builder, location,
                                               element.concreteType, object);
        currentType = cast<sim::ClassHandleType>(element.concreteType);
      }
      Value trueValue = arith::ConstantOp::create(
          builder, location, builder.getI1Type(), builder.getBoolAttr(true));
      cf::BranchOp::create(builder, location, pathMergeBlock,
                           ValueRange{object, trueValue});
      unit.setCurrent(pathMergeBlock);
      object = pathMergeBlock->getArgument(0);
      enabled = pathMergeBlock->getArgument(1);
    }
    Value objectID = sim::SimClassIdOp::create(builder, location, object);
    Value alreadyVisited = arith::ConstantOp::create(
        builder, location, builder.getI1Type(), builder.getBoolAttr(false));
    // The hooks of the receiver itself are called without a plan here.
    if (object.getType() == receiver.getType())
      alreadyVisited = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::eq, objectID,
          sim::SimClassIdOp::create(builder, location, receiver));
    for (const NestedHookRuntime &previous : nestedHookRuntimes) {
      Value sameID =
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                                objectID, previous.objectID);
      Value previousMatch =
          arith::AndIOp::create(builder, location, previous.enabled, sameID);
      alreadyVisited = arith::OrIOp::create(builder, location, alreadyVisited,
                                            previousMatch);
    }
    Value firstVisit = arith::XOrIOp::create(
        builder, location, alreadyVisited,
        arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                  builder.getBoolAttr(true)));
    Value callEnabled =
        arith::AndIOp::create(builder, location, enabled, firstVisit);
    Block *callBlock = unit.addBlock();
    Block *mergeBlock = unit.addBlock();
    cf::CondBranchOp::create(builder, location, callEnabled, callBlock,
                             ValueRange{}, mergeBlock, ValueRange{});
    unit.setCurrent(callBlock);
    if (failed(callHook(hooks.getPre(), object)))
      return failure();
    cf::BranchOp::create(builder, location, mergeBlock);
    unit.setCurrent(mergeBlock);
    nestedHookRuntimes.push_back({hooks, object, callEnabled, objectID});
    // A child can change the receiver's rand_mode, including the mode of
    // the next child. Use the new mask for traversal and solving (18.6.2,
    // 18.8). A skipped hook reaches this same merge with unchanged modes.
    if (hooks.getPre() && modeReference)
      mode = unit.loadRandomizationMode(modeReference, location);
  }
  // Only the mode used to visit the children is needed before their hooks.
  // A child may change the receiver's constraints or reseed it (18.6.2,
  // 18.9, 18.14.1).
  if (constraintModeReference) {
    constraintMode =
        unit.loadRandomizationMode(constraintModeReference, location);
    state =
        sim::SimManagedLoadOp::create(builder, location, i64, stateReference);
    increment = sim::SimManagedLoadOp::create(builder, location, i64,
                                              incrementReference);
  }
  if (failed(checkNestedSelections()))
    return failure();
  nullNestedConstraintMask = constant64(0);
  for (auto constraints :
       nestedConstraintModes.getAsRange<sim::RandomNestedConstraintsAttr>()) {
    sim::RandomNestedObjectAttr nested = constraints.getObject();
    DenseI64ArrayAttr globalIndices = constraints.getGlobalIndices();
    ArrayAttr pathAttr = nested.getPath();
    if (globalIndices.empty() || globalIndices.size() > 64) {
      emitError(location) << "nested constraint-mode plan is malformed";
      return failure();
    }
    uint64_t globalMask = 0;
    for (int64_t index : globalIndices.asArrayRef()) {
      if (index < 0 || static_cast<uint64_t>(index) >= constraintCount ||
          (globalMask & (uint64_t{1} << index)) != 0) {
        emitError(location) << "nested constraint-mode index is malformed";
        return failure();
      }
      globalMask |= uint64_t{1} << index;
    }
    SmallVector<ObjectPathElement> path;
    if (failed(parseNestedObjectPath(pathAttr, path)))
      return failure();
    auto root = loadNestedRoot(RandomObjectSlot(nested), nested.getStorage());
    if (failed(root))
      return failure();
    auto [loadedObject, isNull] = *root;
    uint64_t outerModeIndex = nested.getOuterModeIndex();
    Value outerModeBit = arith::AndIOp::create(
        builder, location, mode, constant64(uint64_t{1} << outerModeIndex));
    Value outerDisabled =
        arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                              outerModeBit, constant64(0));
    Value rootInactive =
        arith::OrIOp::create(builder, location, isNull, outerDisabled);
    Block *disabledBlock = unit.addBlock();
    Block *objectBlock = unit.addBlock();
    Block *mergeBlock = unit.addBlock();
    mergeBlock->addArgument(i64, location);
    mergeBlock->addArgument(builder.getI1Type(), location);
    cf::CondBranchOp::create(builder, location, rootInactive, disabledBlock,
                             ValueRange{}, objectBlock, ValueRange{});

    unit.setCurrent(disabledBlock);
    Value disabledMode = arith::OrIOp::create(builder, location, constraintMode,
                                              constant64(globalMask));
    Value trueValue = arith::ConstantOp::create(
        builder, location, builder.getI1Type(), builder.getBoolAttr(true));
    cf::BranchOp::create(builder, location, mergeBlock,
                         ValueRange{disabledMode, trueValue});

    unit.setCurrent(objectBlock);
    Value object = loadedObject;
    if (object.getType() != nested.getConcrete())
      object = sim::SimClassCastOp::create(builder, location,
                                           nested.getConcrete(), object);
    auto concreteType = nested.getConcrete();
    for (const ObjectPathElement &element : path) {
      sim::SimClassDeclOp currentDeclaration =
          unit.lookupNearestSymbolFrom<sim::SimClassDeclOp>(
              function, concreteType.getClassName());
      while (currentDeclaration &&
             !sim::has<sim::metadata::RandomModeField>(currentDeclaration)) {
        if (!currentDeclaration.getBaseAttr())
          break;
        currentDeclaration = unit.lookupNearestSymbolFrom<sim::SimClassDeclOp>(
            function, currentDeclaration.getBaseAttr());
      }
      auto currentModeField =
          currentDeclaration
              ? sim::get<sim::metadata::RandomModeField>(currentDeclaration)
              : FlatSymbolRefAttr{};
      if (!currentModeField) {
        emitError(location) << "nested constraint path has no rand_mode field";
        return failure();
      }
      Type modeReferenceType = sim::ManagedRefType::get(
          function.getContext(), i64, concreteType.getClassName());
      Value modeReference = sim::SimClassFieldRefOp::create(
          builder, location, modeReferenceType, object, currentModeField);
      Value objectMode = unit.loadRandomizationMode(modeReference, location);
      Value edgeModeBit =
          arith::AndIOp::create(builder, location, objectMode,
                                constant64(uint64_t{1} << element.modeIndex));
      Value edgeDisabled =
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                edgeModeBit, constant64(0));
      FailureOr<Value> loadedEdge = unit.loadRandomObject(
          object, element.slot, element.storageType, location);
      if (failed(loadedEdge))
        return failure();
      Value edgeNull = sim::SimManagedIsNullOp::create(
          builder, location, builder.getI1Type(), *loadedEdge);
      Value edgeInactive =
          arith::OrIOp::create(builder, location, edgeDisabled, edgeNull);
      Block *nextObjectBlock = unit.addBlock();
      cf::CondBranchOp::create(builder, location, edgeInactive, disabledBlock,
                               ValueRange{}, nextObjectBlock, ValueRange{});
      unit.setCurrent(nextObjectBlock);
      object = *loadedEdge;
      if (object.getType() != element.concreteType)
        object = sim::SimClassCastOp::create(builder, location,
                                             element.concreteType, object);
      concreteType = cast<sim::ClassHandleType>(element.concreteType);
    }
    auto nestedModeField = classConstraintModeField(concreteType);
    if (!nestedModeField) {
      emitError(location) << "nested rand object has no constraint_mode field";
      return failure();
    }
    Type nestedModeReferenceType = sim::ManagedRefType::get(
        function.getContext(), i64, concreteType.getClassName());
    Value nestedModeReference = sim::SimClassFieldRefOp::create(
        builder, location, nestedModeReferenceType, object, nestedModeField);
    Value nestedMode =
        unit.loadRandomizationMode(nestedModeReference, location);
    Value mappedMode = arith::AndIOp::create(builder, location, constraintMode,
                                             constant64(~globalMask));
    for (auto [localIndex, globalIndex] :
         llvm::enumerate(globalIndices.asArrayRef())) {
      Value localBit = arith::AndIOp::create(
          builder, location, nestedMode, constant64(uint64_t{1} << localIndex));
      if (static_cast<uint64_t>(globalIndex) > localIndex)
        localBit = arith::ShLIOp::create(
            builder, location, localBit,
            constant64(static_cast<uint64_t>(globalIndex) - localIndex));
      else if (static_cast<uint64_t>(globalIndex) < localIndex)
        localBit = arith::ShRUIOp::create(
            builder, location, localBit,
            constant64(localIndex - static_cast<uint64_t>(globalIndex)));
      mappedMode =
          arith::OrIOp::create(builder, location, mappedMode, localBit);
    }
    Value falseValue = arith::ConstantOp::create(
        builder, location, builder.getI1Type(), builder.getBoolAttr(false));
    cf::BranchOp::create(builder, location, mergeBlock,
                         ValueRange{mappedMode, falseValue});
    unit.setCurrent(mergeBlock);
    constraintMode = mergeBlock->getArgument(0);
    Value allConstraints = constant64(globalMask);
    Value noConstraints = constant64(0);
    Value inactiveMask =
        arith::SelectOp::create(builder, location, mergeBlock->getArgument(1),
                                allConstraints, noConstraints);
    nullNestedConstraintMask = arith::OrIOp::create(
        builder, location, nullNestedConstraintMask, inactiveMask);
  }
  if (staticConstraintStorages) {
    for (auto [index, storage] :
         llvm::enumerate(staticConstraintStorages.asArrayRef())) {
      if (storage < 0)
        continue;
      uint64_t bit = uint64_t{1} << index;
      constraintMode = arith::AndIOp::create(builder, location, constraintMode,
                                             constant64(~bit));
      Value staticMode = unit.loadRandomizationMode(
          unit.staticRandomizationMode(storage, i64, location), location);
      Value disabled =
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                staticMode, constant64(0));
      Value set = constant64(bit);
      Value clear = constant64(0);
      Value selected =
          arith::SelectOp::create(builder, location, disabled, set, clear);
      constraintMode =
          arith::OrIOp::create(builder, location, constraintMode, selected);
    }
  }
  return success();
}

Value RandomizeLowering::constantAssignment(const APInt &value) {
  APInt resized = value.zextOrTrunc(assignmentWidth);
  return arith::ConstantOp::create(
      builder, location, assignmentType,
      builder.getIntegerAttr(assignmentType, resized));
}

Value RandomizeLowering::constantAssignment64(uint64_t value) {
  return constantAssignment(APInt(64, value));
}

// These loops run a single, statically compiled element plan over the live
// indices. A separate unpublished container holds every selected element
// until the ordinary class constraints have also succeeded.
LogicalResult RandomizeLowering::forEachRuntimeIndex(
    Value count, function_ref<LogicalResult(Value)> visit) {
  Block *header = unit.addBlock();
  Block *body = unit.addBlock();
  Block *exit = unit.addBlock();
  Value index = header->addArgument(i64, location);
  cf::BranchOp::create(builder, location, header, ValueRange{constant64(0)});
  unit.setCurrent(header);
  Value more = arith::CmpIOp::create(builder, location,
                                     arith::CmpIPredicate::ult, index, count);
  cf::CondBranchOp::create(builder, location, more, body, ValueRange{}, exit,
                           ValueRange{});
  unit.setCurrent(body);
  if (failed(visit(index)))
    return failure();
  Value next = arith::AddIOp::create(builder, location, index, constant64(1));
  cf::BranchOp::create(builder, location, header, ValueRange{next});
  unit.setCurrent(exit);
  return success();
}

LogicalResult RandomizeLowering::forEachRuntimeElement(
    Value container, Value count, function_ref<LogicalResult(Value)> visit) {
  auto associative = dyn_cast<sim::AssocArrayType>(container.getType());
  if (!associative)
    return forEachRuntimeIndex(count, visit);
  // Associative arrays keep the exact keys installed before the solve
  // (18.4, lrm-2023.txt:34426). Neither traversal inserts missing entries.
  Type keyType = associative.getKeyType();
  Value noKey = createDefaultValue(builder, location, keyType);
  if (!noKey)
    return failure();
  auto first = unit.traverseAssoc(container, noKey, /*direction=*/1,
                                  /*endpoint=*/true, location);
  if (failed(first))
    return failure();
  Block *header = unit.addBlock();
  Block *body = unit.addBlock();
  Block *exit = unit.addBlock();
  Value key = header->addArgument(keyType, location);
  Value exists = header->addArgument(builder.getI1Type(), location);
  cf::BranchOp::create(builder, location, header,
                       ValueRange{first->first, first->second});
  unit.setCurrent(header);
  cf::CondBranchOp::create(builder, location, exists, body, ValueRange{}, exit,
                           ValueRange{});
  unit.setCurrent(body);
  if (failed(visit(key)))
    return failure();
  auto next = unit.traverseAssoc(container, key, /*direction=*/1,
                                 /*endpoint=*/false, location);
  if (failed(next))
    return failure();
  cf::BranchOp::create(builder, location, header,
                       ValueRange{next->first, next->second});
  unit.setCurrent(exit);
  return success();
}

Value RandomizeLowering::readRuntimeElement(Type type, Value container,
                                            Value key) {
  if (isa<sim::AssocArrayType>(container.getType()))
    return sim::SimAssocReadOp::create(builder, location, type, container, key);
  return sim::SimContainerReadOp::create(builder, location, type, container,
                                         key);
}

void RandomizeLowering::writeRuntimeElement(Value container, Value key,
                                            Value element) {
  if (isa<sim::AssocArrayType>(container.getType()))
    sim::SimAssocWriteOp::create(builder, location, container, key, element);
  else
    sim::SimContainerWriteOp::create(builder, location, container, key,
                                     element);
}

Value RandomizeLowering::elementFieldReference(Value object, Type elementType,
                                               FlatSymbolRefAttr field) {
  auto type = cast<sim::ClassHandleType>(object.getType());
  Type reference = sim::ManagedRefType::get(function.getContext(), elementType,
                                            type.getClassName());
  return sim::SimClassFieldRefOp::create(builder, location, reference, object,
                                         field);
}

FlatSymbolRefAttr
RandomizeLowering::classModeField(sim::ClassHandleType handle) {
  auto declaration = unit.lookupNearestSymbolFrom<sim::SimClassDeclOp>(
      function, handle.getClassName());
  while (declaration &&
         !sim::has<sim::metadata::RandomModeField>(declaration) &&
         declaration.getBaseAttr())
    declaration = unit.lookupNearestSymbolFrom<sim::SimClassDeclOp>(
        function, declaration.getBaseAttr());
  return declaration ? sim::get<sim::metadata::RandomModeField>(declaration)
                     : FlatSymbolRefAttr{};
}

FlatSymbolRefAttr
RandomizeLowering::classConstraintModeField(sim::ClassHandleType handle) {
  auto declaration = unit.lookupNearestSymbolFrom<sim::SimClassDeclOp>(
      function, handle.getClassName());
  while (declaration &&
         !sim::has<sim::metadata::ConstraintModeField>(declaration) &&
         declaration.getBaseAttr())
    declaration = unit.lookupNearestSymbolFrom<sim::SimClassDeclOp>(
        function, declaration.getBaseAttr());
  return declaration ? sim::get<sim::metadata::ConstraintModeField>(declaration)
                     : FlatSymbolRefAttr{};
}

LogicalResult
RandomizeLowering::stageElements(semantic::SVCallExpressionOp plan,
                                 Value solvedSize) {
  auto target = sim::get<sim::metadata::RandomElementPlanContainer>(plan);
  auto classElement = sim::get<sim::metadata::RandomClassElementPlan>(plan);
  auto dimensions = sim::get<sim::metadata::RandomElementPlanDimensions>(plan);
  if ((!target && !classElement) || !dimensions || !stateReference)
    return emitError(location) << "invalid runtime-sized element plan";
  Type containerType =
      classElement ? classElement.getContainerType() : target.getType();
  Type handleType =
      TypeSwitch<Type, Type>(containerType)
          .Case<sim::DynamicArrayType, sim::QueueType, sim::AssocArrayType>(
              [](auto array) { return array.getElementType(); });
  Type elementType = classElement ? classElement.getElementFieldType()
                                  : target.getElementType();
  auto containerField =
      classElement ? classElement.getContainerField() : target.getField();
  unsigned modeIndex = classElement ? classElement.getContainerModeIndex()
                                    : target.getModeIndex();
  FlatSymbolRefAttr elementModeField;
  FlatSymbolRefAttr blockModeField;
  if (classElement) {
    elementModeField = classModeField(cast<sim::ClassHandleType>(handleType));
    if (!elementModeField)
      return emitError(location) << "class element has no rand_mode field";
    if (!classElement.getHasDefinition() &&
        sim::get<sim::metadata::RandomConstraintCount>(plan).getInt()) {
      blockModeField =
          classConstraintModeField(cast<sim::ClassHandleType>(handleType));
      if (!blockModeField)
        return emitError(location)
               << "class element has no constraint_mode field";
    }
  }
  Type fieldRef = sim::ManagedRefType::get(function.getContext(), containerType,
                                           objectType.getClassName());
  Value reference = sim::SimClassFieldRefOp::create(builder, location, fieldRef,
                                                    receiver, containerField);
  Value original = sim::SimManagedLoadOp::create(builder, location,
                                                 containerType, reference);
  Value previousSize =
      sim::SimContainerSizeOp::create(builder, location, i64, original);
  Value count = solvedSize ? solvedSize : previousSize;
  Value staged, resized, replacement;
  if (solvedSize) {
    if (!isa<sim::DynamicArrayType, sim::QueueType>(containerType))
      return emitError(location) << "size stage requires a sequential container";
    auto source = unit.ensureSequentialContainer(original, location);
    if (failed(source))
      return failure();
    replacement = sim::SimContainerCreateLikeOp::create(
        builder, location, containerType, *source, *source, count);
    resized = arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                    count, previousSize);
  }
  if (classElement) {
    // Resizing retains the prefix and fills any new slots with null (18.4).
    // Only the retained objects can contribute constraints or consume draws.
    if (solvedSize)
      count = arith::MinUIOp::create(builder, location, count, previousSize);
    // Aliases across containers consume one draw and publish one value,
    // just like repeated indices of the same container (18.4, 18.5.8).
    for (const auto &previous : elementWritebacks)
      if (previous.classElement && previous.classElement.getElementField() ==
                                       classElement.getElementField()) {
        staged = previous.staged;
        break;
      }
    if (!staged) {
      Type inventory = sim::AssocArrayType::get(function.getContext(), i64,
                                                elementType, false, false);
      Value empty = createDefaultValue(builder, location, inventory);
      if (!empty)
        return failure();
      auto allocated = unit.ensureAssocArray(empty, location);
      if (failed(allocated))
        return failure();
      staged = *allocated;
    }
  } else {
    staged = replacement ? replacement
                         : unit.cloneSequentialValue(original, location);
  }
  Value disabled = arith::AndIOp::create(builder, location, mode,
                                         constant64(uint64_t{1} << modeIndex));
  if (checkerOnly)
    disabled = constant64(1);
  else if (sim::has<sim::metadata::RandomizeExplicitProperties>(op))
    disabled = constant64(0);
  Value enabled = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::eq, disabled, constant64(0));
  Value enabledMode = constant64(0);
  Value disabledMode = constant64(1);
  Value rowMode = arith::SelectOp::create(builder, location, enabled,
                                          enabledMode, disabledMode);
  Type refType = sim::RefType::get(function.getContext(), elementType);
  Value initial = createDefaultValue(builder, location, elementType);
  if (!initial)
    return failure();
  Value destination =
      sim::SimRefAllocOp::create(builder, location, refType, initial);

  Value source = solvedSize && !classElement ? staged : original;
  if (failed(forEachRuntimeElement(
          source, count, [&](Value index) -> LogicalResult {
            Value key = index;
            Value elementMode = rowMode;
            Value blockMode = relevantConstraintMode;
            Value rowReceiver = receiver;
            Value old;
            Value existed;
            Block *next = classElement ? unit.addBlock() : nullptr;
            if (classElement) {
              if (!classElement.getHasDefinition() && !checkerOnly) {
                Block *active = unit.addBlock();
                cf::CondBranchOp::create(builder, location, enabled, active,
                                         ValueRange{}, next, ValueRange{});
                unit.setCurrent(active);
              }
              Value object = readRuntimeElement(handleType, original, index);
              if (replacement)
                writeRuntimeElement(replacement, index, object);
              Value null = sim::SimManagedIsNullOp::create(
                  builder, location, builder.getI1Type(), object);
              Block *present = unit.addBlock();
              cf::CondBranchOp::create(
                  builder, location, null,
                  classElement.getHasDefinition() ? elementFailure : next,
                  ValueRange{}, present, ValueRange{});
              unit.setCurrent(present);
              key = sim::SimClassIdOp::create(builder, location, object);
              existed = sim::SimAssocExistsOp::create(
                  builder, location, builder.getI1Type(), staged, key);
              if (!classElement.getHasDefinition()) {
                Block *first = unit.addBlock();
                cf::CondBranchOp::create(builder, location, existed, next,
                                         ValueRange{}, first, ValueRange{});
                unit.setCurrent(first);
              }
              Value slot = elementFieldReference(
                  object, elementType, classElement.getElementField());
              if (blockModeField) {
                rowReceiver = object;
                auto modeRef =
                    elementFieldReference(object, i64, blockModeField);
                blockMode = unit.loadRandomizationMode(modeRef, location);
              }
              old = sim::SimManagedLoadOp::create(builder, location,
                                                  elementType, slot);
              Value childModeRef =
                  elementFieldReference(object, i64, elementModeField);
              Value childMode =
                  unit.loadRandomizationMode(childModeRef, location);
              Value childDisabled = arith::AndIOp::create(
                  builder, location, childMode,
                  constant64(uint64_t{1}
                             << classElement.getElementModeIndex()));
              Value childEnabled = arith::CmpIOp::create(
                  builder, location, arith::CmpIPredicate::eq, childDisabled,
                  constant64(0));
              elementMode = arith::SelectOp::create(
                  builder, location, childEnabled, rowMode, constant64(1));
            } else {
              old = readRuntimeElement(elementType, source, index);
            }
            RandomElementBindings bindings{destination, stateReference,
                                           increment, elementMode, blockMode};
            sim::SimRefStoreOp::create(builder, location, old, destination);
            SmallVector<std::pair<StringRef, Value>> saved;
            llvm::scope_exit restore([&] {
              for (auto [path, binding] : llvm::reverse(saved)) {
                if (binding)
                  values[path] = binding;
                else
                  values.erase(path);
              }
            });
            for (auto dimension : dimensions.getAsRange<DictionaryAttr>()) {
              auto path =
                  dimension.getAs<StringAttr>(foreach_metadata::iteratorPath);
              auto type =
                  dimension.getAs<TypeAttr>(foreach_metadata::iteratorType);
              if (!path || !type)
                return emitError(location)
                       << "element plan has invalid iterator metadata";
              FailureOr<Type> normalized =
                  normalizeSemanticType(type.getValue(), location, function);
              if (failed(normalized))
                return failure();
              FailureOr<Value> key =
                  unit.convert(index, *normalized, true, location, true);
              if (failed(key))
                return failure();
              saved.push_back(
                  {path.getValue(), values.lookup(path.getValue())});
              values[path.getValue()] = *key;
            }
            Value savedThis = thisObject;
            auto restoreReceiver =
                llvm::scope_exit([&] { thisObject = savedThis; });
            thisObject = rowReceiver;
            FailureOr<Value> result = unit.lowerRandomize(plan, {}, &bindings);
            FailureOr<Value> valid = succeeded(result)
                                         ? unit.truthValue(*result, location)
                                         : FailureOr<Value>(failure());
            if (failed(valid))
              return failure();
            Block *stage = unit.addBlock();
            cf::CondBranchOp::create(builder, location, *valid, stage,
                                     ValueRange{}, elementFailure,
                                     ValueRange{});
            unit.setCurrent(stage);
            Value selected = sim::SimRefLoadOp::create(
                builder, location, elementType, destination);
            if (classElement) {
              // Every constrained row has at most one legal value. All
              // occurrences of one object identity must agree on it.
              Block *store = unit.addBlock();
              if (classElement.getHasDefinition()) {
                Block *compare = unit.addBlock();
                cf::CondBranchOp::create(builder, location, existed, compare,
                                         ValueRange{}, store, ValueRange{});
                unit.setCurrent(compare);
                Value previous = readRuntimeElement(elementType, staged, key);
                auto matches = unit.conditionalEqual(
                    previous, selected, elementType, location, true);
                if (failed(matches))
                  return failure();
                cf::CondBranchOp::create(builder, location, *matches, next,
                                         ValueRange{}, elementFailure,
                                         ValueRange{});
              } else {
                cf::BranchOp::create(builder, location, store);
              }
              unit.setCurrent(store);
              writeRuntimeElement(staged, key, selected);
              cf::BranchOp::create(builder, location, next);
              unit.setCurrent(next);
            } else {
              writeRuntimeElement(staged, key, selected);
            }
            return success();
          })))
    return failure();
  // Class plans stage the handles and the per-object field values separately.
  // Walk the retained handles even when publishing a replacement container.
  Value handles = classElement && replacement ? replacement : original;
  elementWritebacks.push_back(
      {handles, staged, count, enabled, classElement, reference, resized});
  return success();
}

LogicalResult RandomizeLowering::planElements() {
  // Static constraint_mode is class-wide, but a null random object member has
  // no variables or constraints in this randomize call. Apply null gating
  // after shared static modes so a globally enabled block cannot resurrect a
  // constraint belonging to an absent child.
  constraintMode = arith::OrIOp::create(builder, location, constraintMode,
                                        nullNestedConstraintMask);
  assignmentWidth = std::max<uint64_t>(64, totalWidth);
  assignmentType = IntegerType::get(function.getContext(), assignmentWidth);
  domainMask = APInt::getLowBitsSet(assignmentWidth, totalWidth);
  domainMaskConstant = arith::ConstantOp::create(
      builder, location, assignmentType,
      builder.getIntegerAttr(assignmentType, domainMask));
  uint64_t propertyModeMask = 0;
  for (const Property &property : planned)
    propertyModeMask |= uint64_t{1} << property.modeIndex;
  for (const ContainerProperty &property : plannedContainers)
    if (!property.inertClassHandles)
      propertyModeMask |= uint64_t{1} << property.modeIndex;
  if (checkerOnly)
    relevantMode = constant64(propertyModeMask);
  else if (sim::has<sim::metadata::RandomizeExplicitProperties>(op))
    relevantMode = constant64(0);
  else
    relevantMode = arith::AndIOp::create(builder, location, mode,
                                         constant64(propertyModeMask));
  if (!checkerOnly &&
      !sim::has<sim::metadata::RandomizeExplicitProperties>(op)) {
    for (const Property &property : planned) {
      uint64_t bit = uint64_t{1} << property.modeIndex;
      if (!property.randomModeStorage) {
        if (property.parentModeMask) {
          Value parentMode = arith::AndIOp::create(
              builder, location, mode, constant64(property.parentModeMask));
          Value parentDisabled =
              arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                    parentMode, constant64(0));
          Value set = constant64(bit);
          Value clear = constant64(0);
          Value selected = arith::SelectOp::create(builder, location,
                                                   parentDisabled, set, clear);
          relevantMode =
              arith::OrIOp::create(builder, location, relevantMode, selected);
        }
        continue;
      }
      relevantMode = arith::AndIOp::create(builder, location, relevantMode,
                                           constant64(~bit));
      Value staticMode = unit.loadRandomizationMode(
          unit.staticRandomizationMode(*property.randomModeStorage, i64,
                                       location),
          location);
      Value ownMode = arith::AndIOp::create(
          builder, location, staticMode, constant64(property.staticModeMask));
      Value disabled = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ne, ownMode, constant64(0));
      Value set = constant64(bit);
      Value clear = constant64(0);
      Value selected =
          arith::SelectOp::create(builder, location, disabled, set, clear);
      relevantMode =
          arith::OrIOp::create(builder, location, relevantMode, selected);
    }
  }
  randomizationEnabled = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::eq, relevantMode, constant64(0));
  allPropertiesDisabled =
      arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                            relevantMode, constant64(propertyModeMask));
  uint64_t constraintModeMask =
      constraintCount == 64 ? UINT64_MAX : (uint64_t{1} << constraintCount) - 1;
  relevantConstraintMode = arith::AndIOp::create(
      builder, location, constraintMode, constant64(constraintModeMask));
  allConstraintsEnabled =
      arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                            relevantConstraintMode, constant64(0));

  elementFailure = elementPlans.empty() ? nullptr : unit.addBlock();

  for (auto plan : elementPlans) {
    if (auto size = sim::get<sim::metadata::RandomElementPlanSize>(plan)) {
      uint64_t index = size.getValue().getZExtValue();
      if (index >= planned.size() || !planned[index].isContainerSize ||
          !stagedSizeProperties.insert(index).second)
        return emitError(location)
               << "element plan has an invalid size candidate";
      resizedPlans.push_back({plan, index});
    } else if (failed(stageElements(plan, {}))) {
      return failure();
    }
  }
  if (!elementWritebacks.empty())
    state = loadRandomState();
  return success();
}

} // namespace talos::simlowering
