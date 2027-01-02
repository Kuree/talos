//===- TalosSourceVerifiers.cpp - Source AST verifiers for Talos ----------===//

#include "talos/Dialect/SemanticTraits.h"
#include "talos/Dialect/Talos/TalosOps.h"

#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/Diagnostics.h"
#include "mlir/IR/SymbolTable.h"

#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallPtrSet.h"

#include <cstdint>
#include <optional>

using namespace mlir;

namespace talos::ir {

static size_t childCount(Operation *op) {
  return op->getRegion(0).empty()
             ? 0
             : op->getRegion(0).front().getOperations().size();
}

// Frontend source references use absolute symbol paths from the enclosing
// module, including across isolated semantic scopes.
static Operation *lookupDefinition(Operation *op, SymbolRefAttr reference,
                                   SymbolTableCollection &symbols) {
  if (!reference)
    return nullptr;
  auto module = op->getParentOfType<ModuleOp>();
  return module ? symbols.lookupSymbolIn(module, reference) : nullptr;
}

static bool isLocalParameter(Operation *parameter) {
  Attribute local = parameter->getAttr("is_local_param");
  return isa_and_nonnull<UnitAttr>(local) ||
         (isa_and_nonnull<BoolAttr>(local) && cast<BoolAttr>(local).getValue());
}

static bool isLetSourceExpression(Operation &op) {
  return isa<SVLetFormalReferenceOp, SVSourceUnaryExpressionOp,
             SVSourceBinaryExpressionOp, SVSourceConditionalExpressionOp,
             SVSourceConcatenationOp>(op) ||
         op.hasTrait<talos::ir::OpTrait::SemanticExpressionNode>();
}

static LogicalResult verifyLetSourceExpression(Operation *op, Region &body,
                                               size_t operands,
                                               bool variadic = false) {
  if (!isa_and_nonnull<SVLetTemplateOp, SVSourceUnaryExpressionOp,
                       SVSourceBinaryExpressionOp,
                       SVSourceConditionalExpressionOp,
                       SVSourceConcatenationOp>(op->getParentOp()) ||
      op->hasAttr("semantic_type"))
    return op->emitOpError("requires an unbound let template expression");
  size_t count = body.empty() ? 0 : body.front().getOperations().size();
  if (body.empty() || (variadic ? count < operands : count != operands) ||
      !llvm::all_of(body.front(), isLetSourceExpression))
    return op->emitOpError("has invalid lexical operands");
  return success();
}

static LogicalResult verifySourceValueExpression(Operation *op, Region &body,
                                                 unsigned operands) {
  if (op->hasAttr("semantic_type"))
    return op->emitOpError(
        "unbound source expression cannot carry an effective type");
  if (!isa_and_nonnull<SVSourceValueDefaultOp, SVSourceClassParameterActualOp,
                       SVSourceUnaryExpressionOp, SVSourceBinaryExpressionOp,
                       SVSourceConditionalExpressionOp,
                       SVSourceParameterActualOp>(op->getParentOp()))
    return op->emitOpError(
        "source expression requires an original value default owner");
  if (childCount(op) != operands)
    return op->emitOpError("source expression has an incorrect operand count");
  if (!body.empty())
    for (Operation &child : body.front())
      if (!isa<SVSourceUnaryExpressionOp, SVSourceBinaryExpressionOp,
               SVSourceConditionalExpressionOp, SVSourceParameterReferenceOp,
               SVIntegerLiteralOp, SVRealLiteralOp>(child))
        return op->emitOpError(
            "source expression operand must be a supported typed node");
  return success();
}

static LogicalResult verifyUniqueOriginalDefault(Operation *op) {
  Operation *owner = op->getParentOp();
  if (!owner || owner->getNumRegions() != 1 || owner->getRegion(0).empty())
    return op->emitOpError("original default requires a declaration owner");
  unsigned count = 0;
  for (Operation &child : owner->getRegion(0).front())
    count += isa<SVSourceValueDefaultOp, SVSourceTypeDefaultOp,
                 SVSourceTypeReferenceDefaultOp, SVSourceUnsupportedDefaultOp>(
        child);
  if (count != 1)
    return op->emitOpError("declaration requires at most one original default");
  return success();
}

static LogicalResult verifyDefaultOwner(Operation *op, bool validOwner) {
  if (!validOwner)
    return op->emitOpError(
        "original type default requires a source type parameter owner");
  if (childCount(op) != 0)
    return op->emitOpError("original type default cannot contain nested nodes");
  return success();
}

static LogicalResult verifyDeclaredTypeOwner(Operation *op, Region &body,
                                             bool concrete) {
  if (!isa_and_nonnull<SVSourceClassPropertySymbolOp,
                       SVSourceClassTypeAliasSymbolOp>(op->getParentOp()))
    return op->emitOpError(
        "declared type requires a source property or typedef owner");
  if (!body.empty() && !body.front().empty())
    return op->emitOpError("declared type cannot contain elaborated nodes");
  if (!concrete && op->hasAttr("semantic_type"))
    return op->emitOpError(
        "unbound declared type cannot carry an effective type");
  return success();
}

static LogicalResult verifyDataDeclaration(Operation *op, Region &body,
                                           TypeAttr semanticType,
                                           std::optional<StringRef> name) {
  if (!isa_and_nonnull<SVGenericClassDefSymbolOp,
                       SVSourceClassDefinitionSymbolOp>(op->getParentOp()))
    return op->emitOpError("source declaration requires a lexical class owner");
  if (semanticType || op->hasAttr("constant_value"))
    return op->emitOpError(
        "source declaration cannot carry an effective payload");
  if (!name || name->empty())
    return op->emitOpError("source declaration requires a declaration name");
  if (body.empty() || !llvm::hasSingleElement(body.front()) ||
      !isa<SVSourceDeclaredTypeOp, SVSourceDeclaredTypeReferenceOp,
           SVSourceUnavailableTypeOp>(body.front().front()))
    return op->emitOpError(
        "source declaration requires exactly one declared-type node");
  for (Operation &sibling : op->getParentOp()->getRegion(0).front())
    if (&sibling != op &&
        isa<SVSourceClassPropertySymbolOp, SVSourceClassTypeAliasSymbolOp,
            SVSourceClassMethodSymbolOp, SVSourceTypeParameterSymbolOp,
            SVSourceValueParameterSymbolOp>(sibling) &&
        sibling.getAttr("name") == op->getAttr("name"))
      return op->emitOpError("duplicates a lexical class declaration name");
  return success();
}

static LogicalResult verifyLexicalDefinition(Operation *op, Region &body,
                                             SymbolRefAttr reference,
                                             StringAttr name, bool isInterface,
                                             bool isGeneric, bool isAbstract,
                                             bool isFinal,
                                             SymbolTableCollection &symbols) {
  if (!reference)
    return success();
  auto source = dyn_cast_or_null<SVSourceClassDefinitionSymbolOp>(
      lookupDefinition(op, reference, symbols));
  if (!source)
    return op->emitOpError("lexical definition must name a source class");
  if (source.getNameAttr() != name || source.getIsInterface() != isInterface)
    return op->emitOpError("lexical definition disagrees with class identity");
  if (isGeneric) {
    if (!source.getIsParameterized())
      return op->emitOpError(
          "generic class requires a parameterized definition");
    if (!body.empty())
      for (Operation &child : body.front())
        if (!isa<SVClassTypeOp>(child))
          return op->emitOpError(
              "realized generic class contains a duplicate source inventory");
  } else {
    if (source.getIsAbstract() != isAbstract || source.getIsFinal() != isFinal)
      return op->emitOpError(
          "lexical definition disagrees with class modifiers");
    if (auto generic =
            dyn_cast_or_null<SVGenericClassDefSymbolOp>(op->getParentOp())) {
      if (generic.getLexicalDefinitionAttr() != reference)
        return op->emitOpError(
            "specialization must retain its generic definition");
      return success();
    }
  }
  auto parent = dyn_cast_or_null<SVClassTypeOp>(op->getParentOp());
  if (!parent)
    return op->emitOpError("nested class requires an enclosing class type");
  Operation *owner = nullptr;
  if (auto parentDefinition = parent.getLexicalDefinitionAttr())
    owner = lookupDefinition(parent, parentDefinition, symbols);
  else if (auto generic = dyn_cast_or_null<SVGenericClassDefSymbolOp>(
               parent->getParentOp()))
    owner = generic;
  if (owner != source->getParentOp())
    return op->emitOpError(
        "lexical definition has a different enclosing class");
  return success();
}

static LogicalResult verifyInstanceActualLeaf(Operation *op,
                                              SymbolRefAttr parameterAttr,
                                              bool expectTypeParameter,
                                              SymbolTableCollection &symbols) {
  auto actual = op->getParentOfType<SVSourceParameterActualOp>();
  Operation *target = symbols.lookupNearestSymbolFrom(op, parameterAttr);
  bool matchesParameter = expectTypeParameter
                              ? isa_and_nonnull<SVTypeParameterSymbolOp>(target)
                              : isa_and_nonnull<SVParameterSymbolOp>(target);
  if (!actual || !matchesParameter ||
      target->getParentOp() != actual->getParentOp())
    return op->emitOpError("parameter actual reference requires an exact "
                           "parameter in the instantiating body");
  return success();
}

LogicalResult SVSourceClassDefinitionSymbolOp::verify() {
  if (!isa_and_nonnull<SVGenericClassDefSymbolOp,
                       SVSourceClassDefinitionSymbolOp>((*this)->getParentOp()))
    return emitOpError("source class requires a lexical class owner");
  if (getSemanticTypeAttr())
    return emitOpError("source class cannot carry an effective type");
  if (!getName() || getName()->empty() || getName()->contains('\0'))
    return emitOpError("source class requires a nonempty declaration name");
  if (!getBody().empty())
    for (Operation &child : getBody().front())
      if (!isa<SVSourceClassDefinitionSymbolOp, SVSourceClassPropertySymbolOp,
               SVSourceClassTypeAliasSymbolOp, SVSourceClassMethodSymbolOp,
               SVSourceClassExtendsOp, SVSourceClassConstraintSymbolOp,
               SVSourceTypeParameterSymbolOp, SVSourceValueParameterSymbolOp>(
              child))
        return emitOpError("source class contains a non-source declaration");
  for (Operation &sibling : (*this)->getBlock()->getOperations())
    if (&sibling != getOperation() &&
        isa<SVSourceClassDefinitionSymbolOp, SVSourceClassPropertySymbolOp,
            SVSourceClassTypeAliasSymbolOp, SVSourceClassMethodSymbolOp,
            SVSourceClassExtendsOp, SVSourceClassConstraintSymbolOp,
            SVSourceTypeParameterSymbolOp, SVSourceValueParameterSymbolOp>(
            sibling) &&
        sibling.getAttr("name") == (*this)->getAttr("name"))
      return emitOpError("duplicates a lexical class declaration name");
  return success();
}

LogicalResult SVClassTypeOp::verifySymbolUses(SymbolTableCollection &symbols) {
  return verifyLexicalDefinition(*this, getBody(), getLexicalDefinitionAttr(),
                                 getNameAttr(), getIsInterface(),
                                 /*isGeneric=*/false, getIsAbstract(),
                                 getIsFinal(), symbols);
}

LogicalResult
SVGenericClassDefSymbolOp::verifySymbolUses(SymbolTableCollection &symbols) {
  return verifyLexicalDefinition(*this, getBody(), getLexicalDefinitionAttr(),
                                 getNameAttr(), getIsInterface(),
                                 /*isGeneric=*/true, /*isAbstract=*/false,
                                 /*isFinal=*/false, symbols);
}

LogicalResult SVSourceClassPropertySymbolOp::verify() {
  return verifyDataDeclaration(*this, getBody(), getSemanticTypeAttr(),
                               getName());
}

LogicalResult SVSourceClassTypeAliasSymbolOp::verify() {
  return verifyDataDeclaration(*this, getBody(), getSemanticTypeAttr(),
                               getName());
}

LogicalResult SVSourceDeclaredTypeOp::verify() {
  if (failed(verifyDeclaredTypeOwner(*this, getBody(), /*concrete=*/true)))
    return failure();
  bool unresolved = false;
  getSemanticType().walk([&](Type type) {
    unresolved |=
        isa<ErrorType, UntypedType, UnboundedType, TypeReferenceType>(type);
  });
  if (unresolved)
    return emitOpError(
        "concrete declared type cannot contain an unresolved type");
  return success();
}

LogicalResult SVSourceDeclaredTypeReferenceOp::verify() {
  return verifyDeclaredTypeOwner(*this, getBody(), /*concrete=*/false);
}

LogicalResult SVSourceDeclaredTypeReferenceOp::verifySymbolUses(
    SymbolTableCollection &symbols) {
  Operation *owner = (*this)->getParentOp();
  Operation *target =
      symbols.lookupNearestSymbolFrom(*this, getDeclarationAttr());
  if (!isa_and_nonnull<SVSourceTypeParameterSymbolOp,
                       SVSourceClassTypeAliasSymbolOp>(target) ||
      target->getParentOp() != owner->getParentOp())
    return emitOpError("declared type reference must name a lexical type in "
                       "the same generic class");
  if (target == owner || !target->isBeforeInBlock(owner))
    return emitOpError(
        "declared type reference must name a preceding lexical type");
  return success();
}

LogicalResult SVSourceUnavailableTypeOp::verify() {
  if (getSyntax().empty())
    return emitOpError(
        "unavailable declared type requires original source text");
  return verifyDeclaredTypeOwner(*this, getBody(), /*concrete=*/false);
}

LogicalResult SVSourceClassExtendsOp::verify() {
  if (!isa_and_nonnull<SVGenericClassDefSymbolOp,
                       SVSourceClassDefinitionSymbolOp, SVClassTypeOp>(
          (*this)->getParentOp()))
    return emitOpError("source extends requires a lexical class owner");
  Operation *owner = (*this)->getParentOp();
  if (auto kind = owner->getAttrOfType<BoolAttr>("is_interface");
      kind && kind.getValue())
    return emitOpError("normal class extends requires a normal class owner");
  if (auto type = dyn_cast<SVClassTypeOp>(owner)) {
    if (type.getLexicalDefinitionAttr() ||
        isa_and_nonnull<SVGenericClassDefSymbolOp>(type->getParentOp()))
      return emitOpError("source extends requires the original lexical owner");
  }
  if (auto generic = dyn_cast<SVGenericClassDefSymbolOp>(owner))
    if (generic.getLexicalDefinitionAttr())
      return emitOpError("source extends requires the original lexical owner");
  if ((*this)->hasAttr("semantic_type"))
    return emitOpError("source extends cannot carry an effective type");
  if (!getBody().empty()) {
    llvm::SmallDenseSet<Attribute, 8> actuals;
    std::optional<bool> named;
    for (Operation &child : getBody().front()) {
      auto actual = dyn_cast<SVSourceClassParameterActualOp>(child);
      if (!actual || !getBaseDefinitionAttr() || getParameterArgumentsAttr())
        return emitOpError(
            "source extends children require exact parameter connections");
      if (!actuals.insert(actual.getParameterAttr()).second)
        return emitOpError("duplicates a class parameter connection");
      bool isNamed = bool(actual.getIsNamedAttr());
      if (named && *named != isNamed)
        return emitOpError("cannot mix ordered and named class connections");
      named = isNamed;
    }
  }
  if (bool(getBaseDefinitionAttr()) == bool(getUnavailableBaseAttr()))
    return emitOpError("source extends requires exactly one base declaration "
                       "or unavailable source form");
  for (StringAttr text : {getUnavailableBaseAttr(), getParameterArgumentsAttr(),
                          getConstructorArgumentsAttr()})
    if (text && (text.getValue().empty() || text.getValue().contains('\0')))
      return emitOpError("unavailable source syntax must be nonempty without "
                         "NUL bytes");
  for (Operation &sibling : (*this)->getBlock()->getOperations())
    if (&sibling != getOperation() && isa<SVSourceClassExtendsOp>(sibling))
      return emitOpError("class has more than one source extends clause");
  return success();
}

LogicalResult
SVSourceClassExtendsOp::verifySymbolUses(SymbolTableCollection &symbols) {
  if (!getBaseDefinitionAttr())
    return success();
  Operation *target = lookupDefinition(*this, getBaseDefinitionAttr(), symbols);
  if (!isa_and_nonnull<SVGenericClassDefSymbolOp,
                       SVSourceClassDefinitionSymbolOp, SVClassTypeOp>(target))
    return emitOpError("base definition must name an exact source class");
  if (auto type = dyn_cast<SVClassTypeOp>(target)) {
    if (type.getLexicalDefinitionAttr() ||
        isa_and_nonnull<SVGenericClassDefSymbolOp>(type->getParentOp()))
      return emitOpError("base definition must name the lexical declaration, "
                         "not a specialization");
  }
  if (auto generic = dyn_cast<SVGenericClassDefSymbolOp>(target))
    if (generic.getLexicalDefinitionAttr())
      return emitOpError("base definition must name the original lexical "
                         "declaration");
  if (target->getAttrOfType<BoolAttr>("is_interface").getValue())
    return emitOpError("normal class extends cannot name an interface class");
  llvm::SmallPtrSet<Operation *, 8> ancestors;
  ancestors.insert((*this)->getParentOp());
  while (target) {
    if (!ancestors.insert(target).second)
      return emitOpError("source class inheritance contains a cycle");
    SVSourceClassExtendsOp next;
    if (!target->getRegion(0).empty())
      for (Operation &child : target->getRegion(0).front())
        if (auto clause = dyn_cast<SVSourceClassExtendsOp>(child)) {
          next = clause;
          break;
        }
    target = next && next.getBaseDefinitionAttr()
                 ? lookupDefinition(next, next.getBaseDefinitionAttr(), symbols)
                 : nullptr;
  }
  return success();
}

// An explicit scalar-instance actual is owned by the instantiating body. The
// target is a full module-root reference into one direct child instance.
LogicalResult SVSourceParameterActualOp::verify() {
  if (!isa_and_nonnull<SVInstanceBodySymbolOp>((*this)->getParentOp()) ||
      (*this)->hasAttr("semantic_type"))
    return emitOpError("parameter actual requires an instantiating body "
                       "and no effective type");
  if (getOrdinal() < 0 || uint64_t(getOrdinal()) > UINT32_MAX)
    return emitOpError("parameter actual ordinal exceeds the compact range");
  bool omitted = bool(getUseDefaultAttr());
  bool unavailable = bool(getUnavailableRhsAttr());
  if ((omitted && (!getIsNamedAttr() || unavailable)) ||
      (unavailable && getUnavailableRhs()->empty()) ||
      childCount(*this) != unsigned(!omitted && !unavailable))
    return emitOpError("parameter actual requires one original RHS, named "
                       "empty syntax, or explicit unavailability");
  if (childCount(*this) &&
      !isa<SVSourceTypeDefaultOp, SVSourceTypeReferenceDefaultOp,
           SVSourceUnaryExpressionOp, SVSourceBinaryExpressionOp,
           SVSourceConditionalExpressionOp, SVSourceParameterReferenceOp,
           SVIntegerLiteralOp, SVRealLiteralOp>(getBody().front().front()))
    return emitOpError("parameter actual has an unsupported RHS node");
  uint64_t expected = 0;
  for (Operation &sibling : (*this)->getParentOp()->getRegion(0).front()) {
    if (&sibling == getOperation())
      break;
    if (auto previous = dyn_cast<SVSourceParameterActualOp>(sibling)) {
      ++expected;
      if (previous.getParameterAttr() == getParameterAttr())
        return emitOpError("duplicates an explicit parameter target");
    }
  }
  if (uint64_t(getOrdinal()) != expected)
    return emitOpError("parameter actual ordinals must be dense source order");
  return success();
}

LogicalResult
SVSourceParameterActualOp::verifySymbolUses(SymbolTableCollection &symbols) {
  auto module = (*this)->getParentOfType<ModuleOp>();
  Operation *target =
      module ? symbols.lookupSymbolIn(module, getParameterAttr()) : nullptr;
  if (!isa_and_nonnull<SVParameterSymbolOp, SVTypeParameterSymbolOp>(target) ||
      isLocalParameter(target))
    return emitOpError("parameter actual must name a nonlocal parameter");
  auto body = dyn_cast_or_null<SVInstanceBodySymbolOp>(target->getParentOp());
  auto instance =
      body ? dyn_cast_or_null<SVInstanceSymbolOp>(body->getParentOp())
           : SVInstanceSymbolOp{};
  if (!instance || instance->getParentOp() != (*this)->getParentOp())
    return emitOpError("parameter actual target must belong to a direct "
                       "child instance");
  if (childCount(*this)) {
    bool type = isa<SVSourceTypeDefaultOp, SVSourceTypeReferenceDefaultOp>(
        getBody().front().front());
    if (type != isa<SVTypeParameterSymbolOp>(target))
      return emitOpError("parameter actual RHS and target kinds disagree");
  }
  return success();
}

LogicalResult SVSourceClassParameterActualOp::verify() {
  if (!isa_and_nonnull<SVSourceClassExtendsOp>((*this)->getParentOp()) ||
      (*this)->hasAttr("semantic_type"))
    return emitOpError("source connection requires an unbound extends owner");
  size_t count = childCount(*this);
  bool isDefault = bool(getUseDefaultAttr());
  StringAttr unavailable = getUnavailableRhsAttr();
  if (isDefault && (!getIsNamedAttr() || unavailable))
    return emitOpError("explicit default connection requires named syntax "
                       "and no unavailable RHS");
  if (unavailable &&
      (unavailable.getValue().empty() || unavailable.getValue().contains('\0')))
    return emitOpError("unavailable RHS must retain nonempty source syntax");
  if (isDefault || unavailable) {
    if (count != 0)
      return emitOpError(
          "default or unavailable connection cannot contain an expression");
    return success();
  }
  if (count != 1 ||
      !isa<SVSourceTypeDefaultOp, SVSourceTypeReferenceDefaultOp,
           SVSourceUnaryExpressionOp, SVSourceBinaryExpressionOp,
           SVSourceConditionalExpressionOp, SVSourceParameterReferenceOp,
           SVIntegerLiteralOp>(getBody().front().front()))
    return emitOpError(
        "source connection requires one typed source expression");
  return success();
}

LogicalResult SVSourceClassParameterActualOp::verifySymbolUses(
    SymbolTableCollection &symbols) {
  auto clause = dyn_cast<SVSourceClassExtendsOp>((*this)->getParentOp());
  Operation *target = lookupDefinition(*this, getParameterAttr(), symbols);
  Operation *base =
      clause && clause.getBaseDefinitionAttr()
          ? lookupDefinition(clause, clause.getBaseDefinitionAttr(), symbols)
          : nullptr;
  if (!isa_and_nonnull<SVSourceValueParameterSymbolOp, SVParameterSymbolOp,
                       SVSourceTypeParameterSymbolOp, SVTypeParameterSymbolOp>(
          target) ||
      target->getParentOp() != base || isLocalParameter(target))
    return emitOpError("connection must name an overridable parameter of "
                       "the exact base class");
  if (!getIsNamedAttr()) {
    size_t ordinal = 0;
    for (Operation &sibling : clause.getBody().front()) {
      if (&sibling == getOperation())
        break;
      ordinal += isa<SVSourceClassParameterActualOp>(sibling);
    }
    Operation *expected = nullptr;
    for (Operation &member : base->getRegion(0).front()) {
      if (!isa<SVSourceValueParameterSymbolOp, SVParameterSymbolOp,
               SVSourceTypeParameterSymbolOp, SVTypeParameterSymbolOp>(
              member) ||
          isLocalParameter(&member))
        continue;
      if (ordinal-- == 0) {
        expected = &member;
        break;
      }
    }
    if (expected != target)
      return emitOpError(
          "ordered connection must follow base parameter declaration order");
  }
  if (!getUseDefaultAttr() && !getUnavailableRhsAttr()) {
    bool isType =
        isa<SVSourceTypeParameterSymbolOp, SVTypeParameterSymbolOp>(target);
    bool typeExpression =
        isa<SVSourceTypeDefaultOp, SVSourceTypeReferenceDefaultOp>(
            getBody().front().front());
    if (isType != typeExpression)
      return emitOpError(
          "connection expression must agree with the formal parameter kind");
  }
  return success();
}

LogicalResult SVSourceClassConstraintSymbolOp::verify() {
  if (!isa_and_nonnull<SVGenericClassDefSymbolOp,
                       SVSourceClassDefinitionSymbolOp>((*this)->getParentOp()))
    return emitOpError("source constraint requires a lexical class owner");
  if (getSemanticTypeAttr())
    return emitOpError("source constraint cannot carry an effective type");
  if (!getName() || getName()->empty() || getName()->contains('\0'))
    return emitOpError(
        "source constraint requires a nonempty declaration name");
  if (!getBody().empty() && !getBody().front().empty())
    return emitOpError("source constraint cannot contain a bound body");
  if (getIsPureAttr() && (!getIsPrototypeAttr() || getHasExternalDefinition()))
    return emitOpError("pure constraint requires a bodyless prototype");
  if (getHasExternalDefinition() && !getIsPrototypeAttr())
    return emitOpError("external constraint definition requires a prototype");
  for (Operation &sibling : (*this)->getBlock()->getOperations())
    if (&sibling != getOperation() &&
        isa<SVSourceClassConstraintSymbolOp, SVSourceClassDefinitionSymbolOp,
            SVSourceClassPropertySymbolOp, SVSourceClassTypeAliasSymbolOp,
            SVSourceClassMethodSymbolOp, SVSourceTypeParameterSymbolOp,
            SVSourceValueParameterSymbolOp>(sibling) &&
        sibling.getAttr("name") == (*this)->getAttr("name"))
      return emitOpError("duplicates a lexical class declaration name");
  return success();
}

LogicalResult SVSourceClassMethodSymbolOp::verify() {
  bool isTask = getSubroutineKind() == SVSubroutineKind::Task;
  if (!isa_and_nonnull<SVGenericClassDefSymbolOp,
                       SVSourceClassDefinitionSymbolOp>((*this)->getParentOp()))
    return emitOpError("source method requires a lexical class owner");
  if (getSemanticTypeAttr())
    return emitOpError("source method cannot carry an effective signature");
  if (!getName() || getName()->empty())
    return emitOpError("source method requires a declaration name");
  if (!getBody().empty() && !getBody().front().empty())
    return emitOpError("source method cannot contain an elaborated body");
  if (getIsConstructorAttr() &&
      (isTask || *getName() != "new" || getIsStaticAttr() || getIsPureAttr() ||
       getIsDeclaredVirtualAttr()))
    return emitOpError(
        "constructor requires a nonstatic, nonvirtual function named new");
  if (getIsStaticAttr() && (getIsDeclaredVirtualAttr() || getIsPureAttr()))
    return emitOpError("static method cannot be virtual or pure");
  if (getIsPureAttr() && !getIsDeclaredVirtualAttr())
    return emitOpError("pure method must be declared virtual");
  if (auto virtuality = getSourceVirtualityAttr()) {
    if ((virtuality.getValue() &&
         (getIsStaticAttr() || getIsConstructorAttr())) ||
        (!virtuality.getValue() &&
         (getIsDeclaredVirtualAttr() || getIsPureAttr())))
      return emitOpError(
          "source virtuality conflicts with declaration modifiers");
  }
  for (Operation &sibling : (*this)->getParentOp()->getRegion(0).front())
    if (&sibling != getOperation() &&
        isa<SVSourceClassMethodSymbolOp, SVSourceValueParameterSymbolOp,
            SVSourceTypeParameterSymbolOp>(sibling) &&
        sibling.getAttr("name") == (*this)->getAttr("name"))
      return emitOpError("duplicates a lexical class declaration name");
  return success();
}

LogicalResult SVSourceTypeParameterSymbolOp::verify() {
  if (!isa_and_nonnull<SVGenericClassDefSymbolOp,
                       SVSourceClassDefinitionSymbolOp>((*this)->getParentOp()))
    return emitOpError("source type parameter requires a lexical class owner");
  if (getSemanticTypeAttr())
    return emitOpError("source type parameter cannot carry an effective type");
  if (!getName() || getName()->empty())
    return emitOpError("source type parameter requires a declaration name");
  for (Operation &sibling : (*this)->getParentOp()->getRegion(0).front()) {
    if (&sibling == getOperation())
      break;
    if (isa<SVSourceTypeParameterSymbolOp, SVSourceValueParameterSymbolOp>(
            sibling) &&
        sibling.getAttr("name") == (*this)->getAttr("name"))
      return emitOpError(
          "duplicates a lexical type parameter declaration name");
  }
  if (childCount(*this) > 1)
    return emitOpError(
        "source type parameter has at most one original default");
  if (childCount(*this) == 1 &&
      !isa<SVSourceTypeDefaultOp, SVSourceTypeReferenceDefaultOp,
           SVSourceUnsupportedDefaultOp>(getBody().front().front()))
    return emitOpError("source type parameter requires a typed default node");
  return success();
}

LogicalResult SVSourceValueParameterSymbolOp::verify() {
  if (!isa_and_nonnull<SVGenericClassDefSymbolOp,
                       SVSourceClassDefinitionSymbolOp>((*this)->getParentOp()))
    return emitOpError("source value parameter requires a lexical class owner");
  if (getSemanticTypeAttr())
    return emitOpError("source value parameter cannot carry an effective type");
  if ((*this)->hasAttr("constant_value"))
    return emitOpError(
        "source value parameter cannot carry an effective value");
  if (!getName() || getName()->empty())
    return emitOpError("source value parameter requires a declaration name");
  for (Operation &sibling : (*this)->getParentOp()->getRegion(0).front()) {
    if (&sibling == getOperation())
      break;
    if (isa<SVSourceValueParameterSymbolOp, SVSourceTypeParameterSymbolOp>(
            sibling) &&
        sibling.getAttr("name") == (*this)->getAttr("name"))
      return emitOpError("duplicates a lexical parameter declaration name");
  }
  if (childCount(*this) > 1 ||
      (childCount(*this) == 1 &&
       !isa<SVSourceValueDefaultOp, SVSourceUnsupportedDefaultOp>(
           getBody().front().front())))
    return emitOpError(
        "source value parameter requires at most one original default");
  return success();
}

LogicalResult SVSourceValueDefaultOp::verify() {
  if (failed(verifyUniqueOriginalDefault(*this)))
    return failure();
  if ((*this)->hasAttr("semantic_type"))
    return emitOpError("unbound source default cannot carry an effective type");
  if (!isa_and_nonnull<SVSourceValueParameterSymbolOp, SVParameterSymbolOp>(
          (*this)->getParentOp()))
    return emitOpError(
        "original value default requires a value parameter owner");
  if (childCount(*this) != 1)
    return emitOpError(
        "original value default requires exactly one expression");
  if (!isa<SVSourceUnaryExpressionOp, SVSourceBinaryExpressionOp,
           SVSourceConditionalExpressionOp, SVSourceParameterReferenceOp,
           SVIntegerLiteralOp, SVRealLiteralOp>(getBody().front().front()))
    return emitOpError(
        "original value default requires a supported typed expression");
  return success();
}

LogicalResult SVSourceParameterReferenceOp::verify() {
  return verifySourceValueExpression(*this, getBody(), /*operands=*/0);
}

LogicalResult
SVSourceParameterReferenceOp::verifySymbolUses(SymbolTableCollection &symbols) {
  if ((*this)->getParentOfType<SVSourceParameterActualOp>())
    return verifyInstanceActualLeaf(*this, getParameterAttr(),
                                    /*expectTypeParameter=*/false, symbols);

  Operation *owner = (*this)->getParentOp();
  while (owner && !isa<SVSourceValueParameterSymbolOp, SVParameterSymbolOp,
                       SVSourceClassParameterActualOp>(owner))
    owner = owner->getParentOp();
  Operation *target =
      symbols.lookupNearestSymbolFrom(*this, getParameterAttr());
  if (isa_and_nonnull<SVSourceClassParameterActualOp>(owner)) {
    if (!isa_and_nonnull<SVSourceValueParameterSymbolOp, SVParameterSymbolOp>(
            target) ||
        target->getParentOp() != owner->getParentOp()->getParentOp() ||
        isLocalParameter(target))
      return emitOpError("class actual value reference must name a value "
                         "parameter in the enclosing class header");
    return success();
  }
  if (!owner ||
      !isa_and_nonnull<SVSourceValueParameterSymbolOp, SVParameterSymbolOp>(
          target) ||
      owner->getParentOp() != target->getParentOp())
    return emitOpError("default reference must name a value parameter in "
                       "the same declaration scope");
  if (target == owner || !target->isBeforeInBlock(owner))
    return emitOpError(
        "default reference must name a preceding value parameter");
  return success();
}

LogicalResult SVLetTemplateOp::verify() {
  Operation *parent = (*this)->getParentOp();
  auto formal = dyn_cast_if_present<SVAssertionPortSymbolOp>(parent);
  if (!isa_and_nonnull<SVLetDeclSymbolOp>(parent) &&
      (!formal || !isa_and_nonnull<SVLetDeclSymbolOp>(formal->getParentOp()) ||
       !formal.getHasDefaultValue()))
    return emitOpError("requires a let declaration or defaulted formal");
  for (Operation &sibling : *(*this)->getBlock())
    if (&sibling != getOperation() &&
        (isa<SVLetTemplateOp>(sibling) || isLetSourceExpression(sibling)))
      return emitOpError("requires a unique lexical template expression");
  if (getBody().empty() || !llvm::hasSingleElement(getBody().front()) ||
      !isLetSourceExpression(getBody().front().front()))
    return emitOpError("requires exactly one lexical expression");
  return success();
}

LogicalResult SVLetFormalReferenceOp::verify() {
  return verifyLetSourceExpression(*this, getBody(), /*operands=*/0);
}

LogicalResult
SVLetFormalReferenceOp::verifySymbolUses(SymbolTableCollection &symbols) {
  auto expression = (*this)->getParentOfType<SVLetTemplateOp>();
  Operation *owner = expression ? expression->getParentOp() : nullptr;
  auto defaulted = dyn_cast_if_present<SVAssertionPortSymbolOp>(owner);
  auto declaration = dyn_cast_if_present<SVLetDeclSymbolOp>(
      defaulted ? defaulted->getParentOp() : owner);
  auto target = symbols.lookupNearestSymbolFrom<SVAssertionPortSymbolOp>(
      *this, getFormalAttr());
  if (!declaration || !target || target->getParentOp() != declaration ||
      (defaulted && !target->isBeforeInBlock(defaulted)))
    return emitOpError("requires an exact visible formal of this let");
  return success();
}

LogicalResult SVSourceUnaryExpressionOp::verify() {
  switch (getOperatorKind()) {
  case SVUnaryOperator::Preincrement:
  case SVUnaryOperator::Predecrement:
  case SVUnaryOperator::Postincrement:
  case SVUnaryOperator::Postdecrement:
    return emitOpError("original default requires a pure unary operation");
  default:
    break;
  }
  if ((*this)->getParentOfType<SVLetTemplateOp>())
    return verifyLetSourceExpression(*this, getBody(), /*operands=*/1);
  return verifySourceValueExpression(*this, getBody(), /*operands=*/1);
}

LogicalResult SVSourceBinaryExpressionOp::verify() {
  if (getOperatorKind() == SVBinaryOperator::LogicalEquivalence)
    return emitOpError(
        "original default operator has no VPI expression encoding");
  if ((*this)->getParentOfType<SVLetTemplateOp>())
    return verifyLetSourceExpression(*this, getBody(), /*operands=*/2);
  return verifySourceValueExpression(*this, getBody(), /*operands=*/2);
}

LogicalResult SVSourceConditionalExpressionOp::verify() {
  if ((*this)->getParentOfType<SVLetTemplateOp>())
    return verifyLetSourceExpression(*this, getBody(), /*operands=*/3);
  return verifySourceValueExpression(*this, getBody(), /*operands=*/3);
}

LogicalResult SVSourceConcatenationOp::verify() {
  return verifyLetSourceExpression(*this, getBody(), getReplicated() ? 2 : 1,
                                   /*variadic=*/true);
}

LogicalResult SVSourceTypeDefaultOp::verify() {
  if (failed(verifyUniqueOriginalDefault(*this)))
    return failure();
  bool validOwner =
      isa_and_nonnull<SVSourceTypeParameterSymbolOp, SVTypeParameterSymbolOp,
                      SVSourceClassParameterActualOp,
                      SVSourceParameterActualOp>((*this)->getParentOp());
  if (failed(verifyDefaultOwner(*this, validOwner)))
    return failure();
  bool unresolved = false;
  getSemanticType().walk([&](Type type) {
    unresolved |=
        isa<ErrorType, UntypedType, UnboundedType, TypeReferenceType>(type);
  });
  if (unresolved)
    return emitOpError(
        "concrete source default cannot contain an unresolved type");
  return success();
}

LogicalResult SVSourceTypeReferenceDefaultOp::verify() {
  if (failed(verifyUniqueOriginalDefault(*this)))
    return failure();
  if ((*this)->hasAttr("semantic_type"))
    return emitOpError("unbound source default cannot carry an effective type");
  bool validOwner =
      isa_and_nonnull<SVSourceTypeParameterSymbolOp, SVTypeParameterSymbolOp,
                      SVSourceClassParameterActualOp,
                      SVSourceParameterActualOp>((*this)->getParentOp());
  return verifyDefaultOwner(*this, validOwner);
}

LogicalResult SVSourceTypeReferenceDefaultOp::verifySymbolUses(
    SymbolTableCollection &symbols) {
  if ((*this)->getParentOfType<SVSourceParameterActualOp>())
    return verifyInstanceActualLeaf(*this, getParameterAttr(),
                                    /*expectTypeParameter=*/true, symbols);

  Operation *owner = (*this)->getParentOp();
  Operation *target =
      symbols.lookupNearestSymbolFrom(*this, getParameterAttr());
  if (isa_and_nonnull<SVSourceClassParameterActualOp>(owner)) {
    if (!isa_and_nonnull<SVSourceTypeParameterSymbolOp,
                         SVTypeParameterSymbolOp>(target) ||
        target->getParentOp() != owner->getParentOp()->getParentOp() ||
        isLocalParameter(target))
      return emitOpError("class actual type reference must name a type "
                         "parameter in the enclosing class header");
    return success();
  }
  if (!isa_and_nonnull<SVSourceTypeParameterSymbolOp, SVTypeParameterSymbolOp>(
          owner) ||
      !isa_and_nonnull<SVSourceTypeParameterSymbolOp, SVTypeParameterSymbolOp>(
          target) ||
      target->getParentOp() != owner->getParentOp())
    return emitOpError("default reference must name a source type parameter "
                       "in the same generic class");
  if (target == owner || !target->isBeforeInBlock(owner))
    return emitOpError(
        "default reference must name a preceding source type parameter");
  return success();
}

LogicalResult SVSourceUnsupportedDefaultOp::verify() {
  if (failed(verifyUniqueOriginalDefault(*this)))
    return failure();
  if ((*this)->hasAttr("semantic_type"))
    return emitOpError("unbound source default cannot carry an effective type");
  bool validOwner =
      isa_and_nonnull<SVSourceTypeParameterSymbolOp, SVTypeParameterSymbolOp,
                      SVSourceValueParameterSymbolOp, SVParameterSymbolOp>(
          (*this)->getParentOp());
  if (failed(verifyDefaultOwner(*this, validOwner)))
    return failure();
  if (getSyntax().empty() || getReason().empty())
    return emitOpError(
        "unsupported default requires source syntax and a reason");
  return success();
}

} // namespace talos::ir
