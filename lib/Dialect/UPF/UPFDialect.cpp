#include "mlir/IR/Builders.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/DialectImplementation.h"
#include "talos/Dialect/UPF/UPFOps.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/ADT/TypeSwitch.h"
#include <cmath>
#include <map>
#include <optional>

#include "talos/Dialect/UPF/UPFDialect.cpp.inc"
#include "talos/Dialect/UPF/UPFEnums.cpp.inc"
#define GET_ATTRDEF_CLASSES
#include "talos/Dialect/UPF/UPFAttrs.cpp.inc"
#define GET_OP_CLASSES
#include "talos/Dialect/UPF/UPFOps.cpp.inc"
namespace talos::upf {
mlir::LogicalResult StateTransitionAttr::verify(
    llvm::function_ref<mlir::InFlightDiagnostic()> error,
    mlir::StringAttr name, mlir::ArrayAttr from, mlir::ArrayAttr to,
    mlir::ArrayAttr paired, bool /*illegal*/) {
  auto named = [](mlir::Attribute value) {
    auto state = mlir::dyn_cast<mlir::StringAttr>(value);
    return state && !state.getValue().empty();
  };
  if (name.getValue().empty() || !llvm::all_of(from, named) ||
      !llvm::all_of(to, named))
    return error() << "transition and endpoint names must be nonempty";
  for (auto pair : paired) {
    auto endpoints = mlir::dyn_cast<mlir::ArrayAttr>(pair);
    if (!endpoints || endpoints.size() != 2 ||
        !llvm::all_of(endpoints, named) || endpoints[0] == endpoints[1])
      return error() << "paired transitions require two distinct state names";
  }
  return mlir::success();
}
mlir::LogicalResult UPFStateTransitionsOp::verify() {
  if (!mlir::isa<mlir::ModuleOp>((*this)->getParentOp()))
    return emitOpError("state transitions must be a module-level declaration");
  llvm::StringSet<> names;
  for (auto row : getTransitions().getAsRange<StateTransitionAttr>())
    if (!names.insert(row.getName().getValue()).second)
      return emitOpError("duplicate transition name ") << row.getName();
  return mlir::success();
}
mlir::LogicalResult
UPFStateTransitionsOp::verifySymbolUses(mlir::SymbolTableCollection &symbols) {
  auto *target = symbols.lookupNearestSymbolFrom(*this, getObjectAttr());
  llvm::StringSet<> states{"ERROR", "UNDEFINED"};
  if (auto set = mlir::dyn_cast_or_null<UPFSupplySetOp>(target)) {
    states.insert("ON");
    states.insert("OFF");
    if (auto catalog = set.getStatesAttr())
      for (auto state : catalog.getAsRange<PowerStateAttr>())
        states.insert(state.getName().getValue());
  } else if (auto group = mlir::dyn_cast_or_null<UPFStateGroupOp>(target)) {
    for (auto state : group.getStates().getAsRange<GroupStateAttr>())
      states.insert(state.getName().getValue());
  } else {
    return emitOpError("state transitions require a supply set or power state group");
  }
  auto known = [&](mlir::ArrayAttr endpoints) {
    return llvm::all_of(endpoints.getAsRange<mlir::StringAttr>(),
                        [&](mlir::StringAttr state) {
                          return states.contains(state.getValue());
                        });
  };
  for (auto row : getTransitions().getAsRange<StateTransitionAttr>()) {
    if (!known(row.getFrom()) || !known(row.getTo()))
      return emitOpError("transition references an unknown power state");
    for (auto pair : row.getPaired().getAsRange<mlir::ArrayAttr>())
      if (!known(pair))
        return emitOpError("paired transition references an unknown power state");
  }
  return mlir::success();
}
mlir::LogicalResult UPFSupplyVariationOp::verify() {
  if (!mlir::isa<mlir::ModuleOp>((*this)->getParentOp()))
    return emitOpError("supply variation must be a module-level declaration");
  double low = getLowAttr().getValueAsDouble();
  double high = getHighAttr().getValueAsDouble();
  if (!std::isfinite(low) || !std::isfinite(high) || low > high)
    return emitOpError("requires a finite, ordered supply variation range");
  return mlir::success();
}
mlir::LogicalResult
UPFSupplyVariationOp::verifySymbolUses(mlir::SymbolTableCollection &symbols) {
  if (!symbols.lookupNearestSymbolFrom<UPFSupplyOp>(*this, getSupplyAttr()))
    return emitOpError("variation references an unknown supply root");
  return mlir::success();
}
mlir::LogicalResult UPFSupplyCorrelationOp::verify() {
  if (!mlir::isa<mlir::ModuleOp>((*this)->getParentOp()))
    return emitOpError("supply correlation must be a module-level declaration");
  if (getSupplies().size() < 2)
    return emitOpError("correlation requires at least two supplies");
  return mlir::success();
}
mlir::LogicalResult
UPFSupplyCorrelationOp::verifySymbolUses(mlir::SymbolTableCollection &symbols) {
  for (auto value : getSupplies())
    if (!symbols.lookupNearestSymbolFrom<UPFSupplyOp>(
            *this, mlir::cast<mlir::FlatSymbolRefAttr>(value)))
      return emitOpError("correlation references an unknown supply root");
  return mlir::success();
}
mlir::LogicalResult UPFSupplyEquivalenceOp::verify() {
  if (!mlir::isa<mlir::ModuleOp>((*this)->getParentOp()))
    return emitOpError("supply equivalence must be a module-level declaration");
  if (getObjects().size() < 2 || getObjects().size() > 4096)
    return emitOpError("equivalence requires between 2 and 4096 supplies");
  return mlir::success();
}
mlir::LogicalResult
UPFSupplyEquivalenceOp::verifySymbolUses(mlir::SymbolTableCollection &symbols) {
  std::optional<bool> sets;
  UPFSupplySetOp first;
  for (auto value : getObjects()) {
    auto *object = symbols.lookupNearestSymbolFrom(
        *this, mlir::cast<mlir::FlatSymbolRefAttr>(value));
    if (!mlir::isa_and_nonnull<UPFSupplyOp, UPFSupplySetOp>(object))
      return emitOpError("equivalence references an unknown supply or set");
    if (object->getParentOp() != (*this)->getParentOp())
      return emitOpError(
          "equivalence operands must be declared in the same module");
    bool isSet = mlir::isa<UPFSupplySetOp>(object);
    if (sets && *sets != isSet)
      return emitOpError("equivalence cannot mix supply roots and supply sets");
    sets = isSet;
    if (auto set = mlir::dyn_cast<UPFSupplySetOp>(object)) {
      if (first &&
          (first.getRequired().size() != set.getRequired().size() ||
           !llvm::all_of(first.getRequired(), [&](mlir::Attribute function) {
             return llvm::is_contained(set.getRequired(), function);
           })))
        return emitOpError("declared equivalent supply sets require identical "
                           "required functions");
      first = set;
    }
  }
  return mlir::success();
}
bool isDesignAttributeModelOnly(llvm::StringRef name) {
  return name == "UPF_is_hard_macro" || name == "UPF_is_soft_macro" ||
         name == "UPF_is_power_aware_model" || name == "UPF_switch_cell_type";
}
mlir::LogicalResult UPFContextsOp::verify() {
  llvm::DenseSet<mlir::StringAttr> roots;
  for (auto value : getRoots()) {
    auto path = mlir::cast<mlir::StringAttr>(value);
    if (path.getValue().empty() || !roots.insert(path).second)
      return emitOpError("context roots must be nonempty and unique");
  }
  return mlir::success();
}
bool isPortAttributeName(llvm::StringRef name) {
  return llvm::is_contained(
      llvm::ArrayRef<llvm::StringRef>{
          "UPF_clamp_value", "UPF_sink_off_clamp_value",
          "UPF_source_off_clamp_value", "UPF_pg_type", "UPF_related_power_port",
          "UPF_related_ground_port", "UPF_related_bias_ports",
          "UPF_driver_supply", "UPF_receiver_supply", "UPF_literal_supply",
          "UPF_feedthrough", "UPF_unconnected", "UPF_is_isolated",
          "UPF_is_analog"},
      name);
}
bool isValidDesignAttributeValue(llvm::StringRef name, mlir::Attribute value) {
  auto string = mlir::dyn_cast<mlir::StringAttr>(value);
  if (!string || isPortAttributeName(name))
    return false;
  auto text = string.getValue();
  if (name == "UPF_is_hard_macro" || name == "UPF_is_soft_macro" ||
      name == "UPF_is_power_aware_model")
    return text == "TRUE" || text == "FALSE";
  if (name == "UPF_retention")
    return symbolizeRetentionPurpose(text).has_value();
  if (name == "UPF_switch_cell_type")
    return text == "coarse_grain" || text == "fine_grain";
  if (name == "UPF_simstate_behavior")
    return llvm::is_contained(
        llvm::ArrayRef<llvm::StringRef>{"ENABLE", "SIMSTATE_ONLY",
                                        "PORT_CORR_ONLY", "DISABLE"},
        text);
  return true;
}
bool isSupplyPGType(llvm::StringRef name) {
  // IEEE 1801-2018 5.6 and 6.48 (upf.txt:4243-4259,11101-11113):
  // standard primary, backup and bias types identify supply ports.
  return llvm::is_contained(
      llvm::ArrayRef<llvm::StringRef>{"primary_power", "primary_ground",
                                      "backup_power", "backup_ground", "nwell",
                                      "pwell", "deepnwell", "deeppwell"},
      name);
}
bool isValidPortAttributeValue(llvm::StringRef name, mlir::Attribute value) {
  auto string = mlir::dyn_cast<mlir::StringAttr>(value);
  if (!string || name.empty() || isDesignAttributeModelOnly(name))
    return false;
  if (name == "UPF_driver_supply" || name == "UPF_receiver_supply")
    return !string.getValue().empty();
  if (name == "UPF_pg_type")
    return isSupplyPGType(string.getValue());
  return isValidDesignAttributeValue(name, value);
}
mlir::LogicalResult UPFPortAttributesOp::verify() {
  if (getPort().empty() || getScope().empty() || getTop().empty() ||
      !isWithinPath(getScope(), getTop()) ||
      (getModel() && getModel()->empty()))
    return emitOpError("requires a port and valid source context");
  int64_t low = getOffsetAttr().getInt(), width = getWidthAttr().getInt(),
          full = getSourceWidthAttr().getInt();
  if (low < 0 || width < 0 || full < 0 ||
      (full == 0 ? low != 0 || width != 0
                 : width == 0 || low > full || width > full - low))
    return emitOpError("port window is outside the declared logical width");
  if (getUpfProperties().empty())
    return emitOpError("requires at least one port property");
  for (auto property : getUpfProperties())
    if (!isValidPortAttributeValue(property.getName(), property.getValue()))
      return emitOpError("invalid or unsupported port attribute property: ")
             << property.getName();
  for (auto [name, reference] :
       {std::pair{"UPF_driver_supply", getDriverSupplyAttr()},
        std::pair{"UPF_receiver_supply", getReceiverSupplyAttr()}}) {
    auto value = getUpfProperties().getAs<mlir::StringAttr>(name);
    if (bool(value) != bool(reference) ||
        (value && value.getValue() != reference.getValue()))
      return emitOpError(
          "port supply property disagrees with its typed reference");
    if (reference && getModel())
      return emitOpError(
          "driver/receiver supply attributes require instance ports");
  }
  return mlir::success();
}
mlir::LogicalResult
UPFPortAttributesOp::verifySymbolUses(mlir::SymbolTableCollection &symbols) {
  for (auto ref : {getDriverSupplyAttr(), getReceiverSupplyAttr()})
    if (ref && !symbols.lookupNearestSymbolFrom<UPFSupplySetOp>(*this, ref))
      return emitOpError("references an unknown port supply set: ") << ref;
  return mlir::success();
}
bool isStaticallyEmptyRetention(RetentionAttr strategy, mlir::Operation *from,
                                mlir::SymbolTableCollection *symbols) {
  if (strategy.getDomainDefault())
    return false;
  for (auto element : strategy.getElements()) {
    auto reference = mlir::dyn_cast<mlir::FlatSymbolRefAttr>(element);
    if (!reference)
      return false;
    auto list = symbols
                    ? symbols->lookupNearestSymbolFrom<UPFRetentionElementsOp>(
                          from, reference)
                    : mlir::SymbolTable::lookupNearestSymbolFrom<
                          UPFRetentionElementsOp>(from, reference);
    if (!list || !list.getElements().empty())
      return false;
  }
  return true;
}
mlir::LogicalResult
HierarchyScopeAttr::verify(llvm::function_ref<mlir::InFlightDiagnostic()> error,
                           mlir::StringAttr path, mlir::StringAttr parent,
                           bool instance) {
  if (!path || path.getValue().empty() || !parent || path == parent)
    return error() << "hierarchy scope requires a path and a distinct parent";
  if (!parent.getValue().empty() &&
      !isWithinPath(path.getValue(), parent.getValue()))
    return error() << "hierarchy parent must be a proper HDL path ancestor";
  return mlir::success();
}
mlir::LogicalResult UPFAssertionControlOp::verify() {
  if (getKind() != "reset" && getKind() != "suspend" && getKind() != "kill")
    return emitOpError("expected reset, suspend, or kill");
  if (getConditionAttr() && getControllingDomainAttr())
    return emitOpError("has both an expression and a controlling domain");
  if (auto targets = getTargetsAttr())
    for (auto target : targets.getAsRange<AssertionTargetAttr>())
      if (!target.getId() ||
          bool(target.getDomain()) == bool(getConditionAttr()))
        return emitOpError("invalid prepared assertion target");
  return mlir::success();
}

mlir::LogicalResult UPFHierarchyOp::verify() {
  if (getScopes().size() > 1048576)
    return emitOpError("hierarchy exceeds 1048576 scopes");
  llvm::DenseSet<mlir::StringAttr> paths;
  for (auto attr : getScopes()) {
    auto scope = mlir::dyn_cast<HierarchyScopeAttr>(attr);
    if (!scope)
      return emitOpError("requires typed HDL hierarchy entries");
    if (!paths.insert(scope.getPath()).second)
      return emitOpError("duplicate HDL hierarchy scope");
  }
  for (auto attr : getScopes()) {
    auto scope = mlir::cast<HierarchyScopeAttr>(attr);
    if (!scope.getParent().getValue().empty() &&
        !paths.contains(scope.getParent()))
      return emitOpError("hierarchy scope references an unknown parent");
  }
  return mlir::success();
}
mlir::LogicalResult UPFRetentionElementsOp::verify() {
  if (getScope().empty())
    return emitOpError("requires a nonempty declaration scope");
  for (auto entries : {getElements(), getExcluded()}) {
    if (entries.size() > 4096)
      return emitOpError("retention selection exceeds 4096 elements");
    for (auto entry : entries)
      if (!mlir::isa<RetentionElementAttr>(entry))
        return emitOpError("requires typed HDL selectors");
  }
  return mlir::success();
}
mlir::LogicalResult UPFDesignAttributesOp::verify() {
  if (!getRetentionAttr() && !getHardMacro() && !getSoftMacro() &&
      (!getUpfPropertiesAttr() || getUpfPropertiesAttr().empty()))
    return emitOpError("requires at least one design attribute");
  if ((getHardMacro() || getSoftMacro()) &&
      getElement().getKind() != RetentionElementKind::Instance)
    return emitOpError("a macro attribute requires an instance");
  if (auto properties = getUpfPropertiesAttr()) {
    for (auto entry : properties)
      if (!isValidDesignAttributeValue(entry.getName(), entry.getValue()))
        return emitOpError("invalid design attribute property: ")
               << entry.getName();
      else if (isDesignAttributeModelOnly(entry.getName()) &&
               getElement().getKind() != RetentionElementKind::Instance)
        return emitOpError(
            "model-derived property requires an instance target");
    for (auto [name, flag] : {std::pair{"UPF_is_hard_macro", getHardMacro()},
                              std::pair{"UPF_is_soft_macro", getSoftMacro()}})
      if (auto value = properties.getAs<mlir::StringAttr>(name)) {
        if (value.getValue() != "TRUE" && value.getValue() != "FALSE")
          return emitOpError("invalid macro property value");
        if ((value.getValue() == "TRUE") != flag)
          return emitOpError("macro flag disagrees with its property");
      }
    if (auto value = properties.getAs<mlir::StringAttr>("UPF_retention"))
      if (!getRetentionAttr() ||
          stringifyRetentionPurpose(*getRetention()) != value.getValue())
        return emitOpError("retention attribute disagrees with its property");
  }
  return mlir::success();
}
mlir::LogicalResult UPFModelAttributesOp::verify() {
  if (getModel().empty() || getScope().empty() || getTop().empty())
    return emitOpError("requires a model and declaration context");
  if (getUpfProperties().empty())
    return emitOpError("requires at least one attribute");
  for (auto entry : getUpfProperties())
    if (!isValidDesignAttributeValue(entry.getName(), entry.getValue()))
      return emitOpError("invalid model attribute property: ")
             << entry.getName();
  return mlir::success();
}
static mlir::Operation *lookupDomain(mlir::SymbolTableCollection &symbols,
                                     mlir::Operation *from,
                                     mlir::FlatSymbolRefAttr name) {
  auto *domain = symbols.lookupNearestSymbolFrom(from, name);
  return mlir::isa_and_nonnull<UPFDomainOp, UPFCompositeDomainOp>(domain)
             ? domain
             : nullptr;
}
static mlir::FlatSymbolRefAttr domainPrimary(mlir::Operation *domain) {
  if (auto physical = mlir::dyn_cast<UPFDomainOp>(domain))
    return physical.getPrimaryAttr();
  return mlir::cast<UPFCompositeDomainOp>(domain).getPrimaryAttr();
}
mlir::LogicalResult UPFCompositeDomainOp::verify() {
  llvm::DenseSet<mlir::Attribute> seen;
  for (auto child : getSubdomains())
    if (!seen.insert(child).second)
      return emitOpError("composite subdomain references must be unique");
  return mlir::success();
}
mlir::LogicalResult
UPFCompositeDomainOp::verifySymbolUses(mlir::SymbolTableCollection &symbols) {
  auto primary =
      symbols.lookupNearestSymbolFrom<UPFSupplySetOp>(*this, getPrimaryAttr());
  if (!primary || primary.getStrategyAttr() ||
      primary.getOwnerAttr() !=
          mlir::FlatSymbolRefAttr::get(getContext(), getSymName()))
    return emitOpError(
        "composite primary must reference its own supply-set handle");
  // Global cycles and equivalence need one module-wide relation analysis.
  // Keep symbol verification independent of normalization and compiler passes.
  for (auto value : getSubdomains()) {
    auto ref = mlir::cast<mlir::FlatSymbolRefAttr>(value);
    auto *child = lookupDomain(symbols, *this, ref);
    if (!child)
      return emitOpError("references an unknown composite subdomain: ") << ref;
    if (child == getOperation())
      return emitOpError("cycle in composite domain composition");
    auto childPrimary = domainPrimary(child);
    if (!childPrimary ||
        !symbols.lookupNearestSymbolFrom<UPFSupplySetOp>(child, childPrimary))
      return emitOpError("subdomain requires a resolved primary supply set");
  }
  return mlir::success();
}
mlir::LogicalResult
DomainExtentAttr::verify(llvm::function_ref<mlir::InFlightDiagnostic()> error,
                         mlir::ArrayAttr included, mlir::ArrayAttr excluded) {
  std::map<llvm::StringRef, bool, InstancePathLess> boundaries;
  for (auto [entries, value] :
       {std::pair{included, true}, std::pair{excluded, false}})
    for (auto entry : entries) {
      auto path = mlir::dyn_cast<mlir::StringAttr>(entry);
      if (!path || path.getValue().empty())
        return error() << "extent boundary must be a nonempty instance path";
      if (!boundaries.emplace(path.getValue(), value).second)
        return error() << "extent boundary must be unique";
    }
  llvm::SmallVector<std::pair<llvm::StringRef, bool>> ancestors;
  for (auto [path, included] : boundaries) {
    while (!ancestors.empty() && !isWithinPath(path, ancestors.back().first))
      ancestors.pop_back();
    bool parentIncluded = !ancestors.empty() && ancestors.back().second;
    if (included == parentIncluded)
      return error()
             << "extent boundaries must alternate inclusion and exclusion";
    ancestors.emplace_back(path, included);
  }
  return mlir::success();
}
bool UPFDomainOp::containsPath(llvm::StringRef path) {
  auto extent = getExtentAttr();
  auto included = extent ? extent.getIncluded() : getElements();
  auto excluded = extent ? extent.getExcluded() : getExcludedElementsAttr();
  size_t includeLength = 0, excludeLength = 0;
  for (auto entry : included) {
    auto root = mlir::cast<mlir::StringAttr>(entry).getValue();
    if (isWithinPath(path, root))
      includeLength = std::max(includeLength, root.size());
  }
  if (excluded)
    for (auto entry : excluded) {
      auto root = mlir::cast<mlir::StringAttr>(entry).getValue();
      if (isWithinPath(path, root))
        excludeLength = std::max(excludeLength, root.size());
    }
  return includeLength > excludeLength;
}
std::optional<PartialOnTranslation>
getPartialOnTranslation(mlir::Operation *operation) {
  auto module = mlir::dyn_cast<mlir::ModuleOp>(operation);
  if (!module)
    module = operation->getParentOfType<mlir::ModuleOp>();
  if (module)
    if (auto value = module->getAttrOfType<PartialOnTranslationAttr>(
            partialOnTranslationName))
      return value.getValue();
  return std::nullopt;
}
mlir::LogicalResult PartialOnTranslationAttr::verify(
    llvm::function_ref<mlir::InFlightDiagnostic()> error,
    PartialOnTranslation value) {
  if (value != PartialOnTranslation::Off &&
      value != PartialOnTranslation::FullOn)
    return error() << "PARTIAL_ON translation must be OFF or FULL_ON";
  return mlir::success();
}
mlir::LogicalResult
UPFDialect::verifyOperationAttribute(mlir::Operation *operation,
                                     mlir::NamedAttribute attribute) {
  if (attribute.getName().strref() == partialOnTranslationName &&
      (!mlir::isa<mlir::ModuleOp>(operation) ||
       !mlir::isa<PartialOnTranslationAttr>(attribute.getValue())))
    return operation->emitOpError(
        "upf.partial_on_translation requires a typed module-level policy");
  return mlir::success();
}
mlir::LogicalResult SupplyExpressionTokenAttr::verify(
    llvm::function_ref<mlir::InFlightDiagnostic()> error,
    SupplyExpressionOpcode opcode, mlir::FlatSymbolRefAttr supply,
    mlir::StringAttr function, mlir::IntegerAttr value, mlir::FloatAttr real,
    mlir::ArrayAttr originFunctions) {
  using O = SupplyExpressionOpcode;
  if (opcode == O::State || opcode == O::Voltage) {
    if (!supply || value || real ||
        (function &&
         !llvm::is_contained(getSupplyFunctionNames(), function.getValue())))
      return error() << "supply reference requires a root and optional "
                        "standard function only";
    if (originFunctions) {
      if (function)
        return error()
               << "a qualified supply function cannot carry raw origin roles";
      llvm::StringSet<> names;
      for (auto attr : originFunctions) {
        auto name = mlir::dyn_cast<mlir::StringAttr>(attr);
        if (!name ||
            !llvm::is_contained(getSupplyFunctionNames(), name.getValue()) ||
            !names.insert(name.getValue()).second)
          return error()
                 << "supply origin roles must be unique standard functions";
      }
    }
  } else if (opcode == O::StateValue || opcode == O::Boolean) {
    unsigned width = opcode == O::Boolean ? 1 : 32;
    if (supply || function || originFunctions || real || !value ||
        !value.getType().isSignlessInteger(width) ||
        (opcode == O::StateValue && (value.getInt() < 0 || value.getInt() > 3)))
      return error()
             << "supply state/bool literal has an invalid type or value";
  } else if (opcode == O::Real) {
    if (supply || function || originFunctions || value || !real ||
        !real.getType().isF64() || !real.getValue().isFinite())
      return error() << "supply real literal requires one finite f64 value";
  } else if (opcode > O::Or || supply || function || originFunctions || value ||
             real)
    return error() << "supply operator cannot carry operand fields";
  return mlir::success();
}
mlir::LogicalResult SupplyExpressionAttr::verify(
    llvm::function_ref<mlir::InFlightDiagnostic()> error,
    mlir::ArrayAttr tokens) {
  using O = SupplyExpressionOpcode;
  enum Kind { Boolean, State, Real };
  llvm::SmallVector<std::pair<Kind, unsigned>> stack;
  if (tokens.empty() || tokens.size() > 4096)
    return error() << "supply expression requires 1..4096 tokens";
  for (auto attr : tokens) {
    auto token = mlir::dyn_cast<SupplyExpressionTokenAttr>(attr);
    if (!token)
      return error() << "supply expression contains a non-token attribute";
    O code = token.getOpcode();
    if (code <= O::Boolean) {
      stack.emplace_back(code == O::State || code == O::StateValue ? State
                         : code == O::Voltage || code == O::Real   ? Real
                                                                   : Boolean,
                         1);
      continue;
    }
    bool unary = code == O::Not || code == O::BitNot;
    if (stack.size() < (unary ? 1u : 2u))
      return error() << "supply expression postfix stack underflow";
    auto right = stack.pop_back_val(),
         left = unary ? right : stack.pop_back_val();
    bool comparison = code >= O::Less && code <= O::NotEqual;
    if (comparison) {
      if (left.first != right.first ||
          (code != O::Equal && code != O::NotEqual && left.first != Real))
        return error() << "supply comparison requires compatible operand types";
    } else if (left.first != Boolean || right.first != Boolean)
      return error() << "supply Boolean operator requires Boolean operands";
    unsigned height = std::max(left.second, right.second) + 1;
    if (height > 256)
      return error() << "supply expression tree exceeds 256 levels";
    stack.emplace_back(Boolean, height);
  }
  if (stack.size() != 1 || stack.back().first != Boolean)
    return error() << "supply expression must produce one Boolean value";
  return mlir::success();
}
mlir::LogicalResult CrossingSelectorAttr::verify(
    llvm::function_ref<mlir::InFlightDiagnostic()> error, mlir::StringAttr path,
    bool) {
  if (!path || path.getValue().empty())
    return error() << "crossing selector requires a resolved HDL path";
  return mlir::success();
}
mlir::LogicalResult IsolationStrategyAttr::verify(
    llvm::function_ref<mlir::InFlightDiagnostic()> error, mlir::StringAttr name,
    mlir::StringAttr top, mlir::StringAttr control, mlir::ArrayAttr elements,
    mlir::ArrayAttr excluded, mlir::ArrayAttr supplies, bool noIsolation,
    bool, bool, bool, bool latch, int64_t clamp) {
  if (!name || name.getValue().empty() || (top && top.getValue().empty()))
    return error() << "isolation strategy requires a name and valid scope";
  if (bool(control) == noIsolation || (control && control.getValue().empty()))
    return error() << "an isolating strategy requires a control signal";
  auto selectors = [](mlir::ArrayAttr values) {
    return llvm::all_of(values, [](mlir::Attribute value) {
      return mlir::isa<CrossingSelectorAttr>(value);
    });
  };
  if (!excluded || !selectors(excluded) || (elements && !selectors(elements)))
    return error() << "isolation requires typed element selectors";
  if (supplies && !llvm::all_of(supplies, [](mlir::Attribute item) {
        return mlir::isa<mlir::FlatSymbolRefAttr>(item);
      }))
    return error() << "isolation supply requires supply-set references";
  if (clamp < 0 || clamp > 1 || (latch && clamp != 0))
    return error() << "isolation requires a 0, 1 or latch clamp";
  return mlir::success();
}

mlir::LogicalResult RepeaterStrategyAttr::verify(
    llvm::function_ref<mlir::InFlightDiagnostic()> error, mlir::StringAttr name,
    mlir::ArrayAttr elements, mlir::ArrayAttr excluded,
    mlir::FlatSymbolRefAttr supply) {
  if (!name || name.getValue().empty() || !supply)
    return error() << "repeater strategy requires a name and supply set";
  auto selectors = [](mlir::ArrayAttr values) {
    return llvm::all_of(values, [](mlir::Attribute value) {
      return mlir::isa<CrossingSelectorAttr>(value);
    });
  };
  if (!excluded || !selectors(excluded) || (elements && !selectors(elements)))
    return error() << "repeater requires typed element selectors";
  return mlir::success();
}

namespace {
bool validRefinementName(mlir::StringAttr name, mlir::StringAttr parent) {
  if (!name || name.getValue().empty() || name.getValue() == "ERROR" ||
      name.getValue() == "UNDEFINED")
    return false;
  auto [prefix, suffix] = name.getValue().rsplit('.');
  if (name.getValue().contains('.') &&
      (!parent || prefix.empty() || suffix.empty() || parent.getValue() != prefix))
    return false;
  return !parent || (!parent.getValue().empty() && parent != name &&
                     parent.getValue() != "ERROR" &&
                     parent.getValue() != "UNDEFINED");
}

template <typename Row>
mlir::LogicalResult verifyRefinements(mlir::Operation *op,
                                      mlir::ArrayAttr rows,
                                      llvm::StringSet<> implicit = {}) {
  llvm::StringMap<llvm::StringRef> parents;
  for (auto row : rows.getAsRange<Row>())
    parents.try_emplace(row.getName().getValue(),
                        row.getAbstractState() ? row.getAbstractState().getValue()
                                               : llvm::StringRef{});
  for (const auto &entry : parents) {
    auto parent = entry.getValue();
    unsigned remaining = parents.size();
    while (!parent.empty()) {
      auto next = parents.find(parent);
      if (next == parents.end()) {
        if (implicit.contains(parent))
          break;
        return op->emitOpError("unknown abstract power state ") << parent;
      }
      if (remaining-- == 0)
        return op->emitOpError("cyclic refinement of power state ")
               << entry.getKey();
      parent = next->getValue();
    }
  }
  return mlir::success();
}
} // namespace

mlir::LogicalResult
PowerStateAttr::verify(llvm::function_ref<mlir::InFlightDiagnostic()> error,
                       mlir::StringAttr name, SupplyExpressionAttr condition,
                       Simstate simstate, bool illegal,
                       ExpressionAttr logicCondition, mlir::StringAttr abstractState) {
  if (!validRefinementName(name, abstractState))
    return error() << "power state requires a supported simple state name";
  if (simstate > Simstate::NotNormal ||
      ((condition || logicCondition) && !abstractState &&
       simstate == Simstate::Unspecified))
    return error()
           << "active power-state predicates require a supported simstate";
  if ((name.getValue() == "ON" &&
       (simstate != Simstate::Normal || abstractState)) ||
      (name.getValue() == "OFF" &&
       (simstate != Simstate::Corrupt || abstractState)))
    return error() << "predefined ON/OFF simstates are fixed NORMAL/CORRUPT";
  return mlir::success();
}
mlir::LogicalResult
ReplaySelectorAttr::verify(llvm::function_ref<mlir::InFlightDiagnostic()> error,
                           mlir::StringAttr instance,
                           mlir::StringAttr process) {
  if (bool(instance) == bool(process) ||
      (instance && instance.getValue().empty()) ||
      (process && process.getValue().empty()))
    return error()
           << "replay selector requires one HDL instance or process path";
  return mlir::success();
}

mlir::LogicalResult UPFReplayOp::verify() {
  if (!mlir::isa<mlir::ModuleOp>((*this)->getParentOp()))
    return emitOpError("requires a module-level replay declaration");
  if (!getElementsAttr() && !getDomainAttr())
    return emitOpError("requires replay elements or a selection domain");
  return mlir::success();
}

mlir::LogicalResult
UPFReplayOp::verifySymbolUses(mlir::SymbolTableCollection &symbols) {
  if (auto domain = getDomainAttr();
      domain && !symbols.lookupNearestSymbolFrom<UPFDomainOp>(*this, domain))
    return emitOpError("references an unknown physical selection domain");
  if (auto domain = getControllerAttr();
      domain && !symbols.lookupNearestSymbolFrom<UPFDomainOp>(*this, domain))
    return emitOpError("references an unknown physical controlling domain");
  return mlir::success();
}

mlir::LogicalResult
StateReferenceAttr::verify(llvm::function_ref<mlir::InFlightDiagnostic()> error,
                           mlir::FlatSymbolRefAttr object,
                           mlir::StringAttr state) {
  if (!object || object.getValue().empty() || !state ||
      state.getValue().empty())
    return error() << "power-state reference requires an object and a state";
  return mlir::success();
}

mlir::LogicalResult
GroupStateAttr::verify(llvm::function_ref<mlir::InFlightDiagnostic()> error,
                       mlir::StringAttr name, StateLogicAttr condition,
                       bool illegal, mlir::StringAttr abstractState) {
  if (!validRefinementName(name, abstractState))
    return error() << "group power state requires a supported state name";
  return mlir::success();
}

mlir::LogicalResult UPFStateGroupOp::verify() {
  llvm::StringSet<> names;
  size_t tokens = 0;
  for (auto row : getStates().getAsRange<GroupStateAttr>()) {
    if (!names.insert(row.getName().getValue()).second)
      return emitOpError("duplicate group power-state name");
    if (auto condition = row.getCondition())
      tokens += condition.getTokens().size();
  }
  if (names.size() > 256 || tokens > 65536)
    return emitOpError("group catalog exceeds 256 states or 65536 tokens");
  return verifyRefinements<GroupStateAttr>(*this, getStates());
}

mlir::LogicalResult
UPFStateGroupOp::verifySymbolUses(mlir::SymbolTableCollection &symbols) {
  if (auto domain = getDomainAttr();
      domain && !lookupDomain(symbols, *this, domain))
    return emitOpError("power-state catalog references an unknown domain");
  for (auto row : getStates().getAsRange<GroupStateAttr>()) {
    if (!row.getCondition())
      continue;
    for (auto attr : row.getCondition().getTokens()) {
      auto ref = mlir::dyn_cast<StateReferenceAttr>(attr);
      if (!ref)
        continue;
      auto target = symbols.lookupNearestSymbolFrom(*this, ref.getObject());
      auto set = mlir::dyn_cast_or_null<UPFSupplySetOp>(target);
      auto group = mlir::dyn_cast_or_null<UPFStateGroupOp>(target);
      if (!set && !group)
        return emitOpError(
                   "requires a supply set or group for state reference ")
               << ref.getObject();
      auto state = ref.getState();
      if (state.getValue() == "ERROR" || state.getValue() == "UNDEFINED")
        continue;
      if (set && (state.getValue() == "ON" || state.getValue() == "OFF"))
        continue;
      if (set && set.getStatesAttr() &&
          llvm::any_of(
              set.getStatesAttr().getAsRange<PowerStateAttr>(),
              [&](auto candidate) { return candidate.getName() == state; }))
        continue;
      if (group && llvm::any_of(group.getStates().getAsRange<GroupStateAttr>(),
                                [&](auto candidate) {
                                  return candidate.getName() == state;
                                }))
        continue;
      return emitOpError("references unknown power state ")
             << state << " of " << ref.getObject();
    }
  }
  return mlir::success();
}

mlir::LogicalResult UPFSupplyOp::verify() {
  if (auto object = getHdlObjectAttr(); object && object.getValue().empty())
    return emitOpError("requires a nonempty implemented HDL supply path");
  // 6.50/9.7.1: anonymous verification retention supplies are sources with
  // fixed FULL_ON values, distinct from a switch's computed output root.
  if (getAlwaysOn() && (getWritable() || (getInitialValue() & 3) != 1))
    return emitOpError(
        "always-on supply must be protected and initially FULL_ON");
  // IEEE 1801-2018 9.2.1 and 11.2: one packed value per root, not per name.
  // Bits [1:0] are supply state; [33:2] are signed32 microvolt bits.
  if (getNames().empty())
    return emitOpError("requires at least one absolute supply handle name");
  llvm::StringSet<> names;
  for (auto attr : getNames()) {
    auto name = mlir::cast<mlir::StringAttr>(attr).getValue();
    if (!name.starts_with('/') || name.size() < 2 || !names.insert(name).second)
      return emitOpError("supply names must be unique absolute handle IDs");
  }
  if ((uint64_t(getInitialValue()) >> 34) != 0)
    return emitOpError(
        "initial supply value exceeds the packed state/voltage layout");
  return mlir::success();
}
mlir::LogicalResult UPFHDLSupplyInputOp::verify() {
  if (!mlir::isa<mlir::ModuleOp>((*this)->getParentOp()) || getPort().empty())
    return emitOpError("requires a module-level HDL supply input path");
  return mlir::success();
}
mlir::LogicalResult
UPFHDLSupplyInputOp::verifySymbolUses(mlir::SymbolTableCollection &symbols) {
  if (!symbols.lookupNearestSymbolFrom<UPFSupplyOp>(*this, getSupplyAttr()))
    return emitOpError("references an unknown supply root");
  return mlir::success();
}
mlir::LogicalResult
UPFSupplySetOp::verifySymbolUses(mlir::SymbolTableCollection &symbols) {
  for (auto binding : getFunctions())
    if (!symbols.lookupNearestSymbolFrom<UPFSupplyOp>(
            *this, mlir::cast<mlir::FlatSymbolRefAttr>(binding.getValue())))
      return emitOpError("references an unknown function supply root");
  if (auto owner = getOwnerAttr(); owner && !lookupDomain(symbols, *this, owner))
    return emitOpError("references an unknown owning domain");
  if (auto strategy = getStrategyAttr()) {
    auto owner =
        symbols.lookupNearestSymbolFrom<UPFDomainOp>(*this, getOwnerAttr());
    if (!owner)
      return emitOpError("retention strategy requires a physical owning domain");
    bool found = false;
    if (auto retentions = owner.getRetentionsAttr())
      for (auto attribute : retentions) {
        auto retention = mlir::cast<RetentionAttr>(attribute);
        found |= retention.getName() == strategy &&
                 (retention.getRetentionSupply().getValue() == getSymName() ||
                  retention.getPrimarySupply().getValue() == getSymName());
      }
    if (!found)
      return emitOpError("references an unknown owning retention strategy");
  }
  if (auto binding = getBindingAttr()) {
    auto links = getAssociatedAttr();
    if (!getStrategyAttr() ||
        !symbols.lookupNearestSymbolFrom<UPFSupplySetOp>(*this, binding) ||
        binding.getValue() == getSymName() || !links ||
        !llvm::is_contained(links, binding))
      return emitOpError(
          "strategy binding must reference an associated supplier");
  }
  if (auto links = getAssociatedAttr())
    for (auto attr : links) {
      auto other = symbols.lookupNearestSymbolFrom<UPFSupplySetOp>(
          *this, mlir::cast<mlir::FlatSymbolRefAttr>(attr));
      if (!other)
        return emitOpError("references an unknown associated supply set");
      for (auto function : getSupplyFunctionNames())
        if (getFunctions().get(function) != other.getFunctions().get(function))
          return emitOpError(
              "associated supply sets must share corresponding function roots");
      for (auto required : other.getRequired())
        if (!llvm::is_contained(getRequired(), required))
          return emitOpError(
              "associated required functions must propagate to both sets");
      for (auto required : getRequired())
        if (!llvm::is_contained(other.getRequired(), required))
          return emitOpError(
              "associated required functions must propagate to both sets");
      auto back = other.getAssociatedAttr();
      if (!back || !llvm::is_contained(back, mlir::FlatSymbolRefAttr::get(
                                                 getContext(), getSymName())))
        return emitOpError(
            "supply-set associations must record reciprocal links");
    }
  if (auto states = getStatesAttr())
    for (auto attr : states) {
      auto state = mlir::cast<PowerStateAttr>(attr);
      if (!state.getCondition())
        continue;
      bool powerOrGround = false;
      for (auto attr : state.getCondition().getTokens()) {
        auto token = mlir::cast<SupplyExpressionTokenAttr>(attr);
        if (!token.getSupply())
          continue;
        auto root = symbols.lookupNearestSymbolFrom<UPFSupplyOp>(
            *this, token.getSupply());
        if (!root)
          return emitOpError("predicate references an unknown supply root");
        if (!root.getWritable() && !root.getAlwaysOn() &&
            token.getSupply() != getFunctions().get("power"))
          return emitOpError("predicates on other computed switch outputs are "
                             "not implemented");
        if (auto function = token.getFunction()) {
          if (getFunctions().get(function.getValue()) != token.getSupply())
            return emitOpError(
                "predicate function origin must match this supply set");
          if (!llvm::is_contained(getRequired(), function))
            return emitOpError(
                "predicate functions must be required functions");
          powerOrGround |=
              function.getValue() == "power" || function.getValue() == "ground";
        } else if (auto origins = token.getOriginFunctions()) {
          for (auto attr : origins) {
            auto function = mlir::cast<mlir::StringAttr>(attr);
            if (getFunctions().get(function.getValue()) != token.getSupply() ||
                !llvm::is_contained(getRequired(), function))
              return emitOpError("resolved predicate roles must match required "
                                 "function origins");
            powerOrGround |= function.getValue() == "power" ||
                             function.getValue() == "ground";
          }
        } else {
          for (auto attr : getPopulatedFunctions()) {
            auto function = mlir::cast<mlir::StringAttr>(attr).getValue();
            if (getFunctions().get(function) != token.getSupply())
              continue;
            if (!llvm::is_contained(getRequired(), attr))
              return emitOpError("raw predicate references must preserve "
                                 "required function usage");
            powerOrGround |= function == "power" || function == "ground";
          }
        }
      }
      if (!powerOrGround)
        return emitOpError(
            "predicate must reference this set's power or ground function");
    }
  return mlir::success();
}
mlir::ArrayAttr UPFSupplySetOp::getPopulatedFunctions() {
  auto functions = getMaterializedFunctionsAttr();
  return functions ? functions : getRequired();
}
mlir::LogicalResult UPFSupplySetOp::verify() {
  if (auto strategy = getStrategyAttr();
      strategy && (strategy.getValue().empty() || !getOwnerAttr()))
    return emitOpError(
        "strategy supply handle requires a name and owning domain");
  // IEEE 1801-2018 6.26: all six functions exist; requiredness is separate
  // and usage-derived (4.5.4.7). Set identity survives electrical association.
  if (getFunctions().size() != getSupplyFunctionNames().size())
    return emitOpError("requires exactly the six standard supply functions");
  for (auto binding : getFunctions())
    if (!llvm::is_contained(getSupplyFunctionNames(),
                            binding.getName().strref()) ||
        !mlir::isa<mlir::FlatSymbolRefAttr>(binding.getValue()))
      return emitOpError("function bindings must map standard functions to "
                         "flat supply root references");
  llvm::StringSet<> required;
  for (auto attr : getRequired()) {
    auto name = mlir::cast<mlir::StringAttr>(attr).getValue();
    if (!llvm::is_contained(getSupplyFunctionNames(), name) ||
        !required.insert(name).second)
      return emitOpError(
          "required functions must be unique standard supply functions");
  }
  if (auto functions = getMaterializedFunctionsAttr()) {
    llvm::StringSet<> materialized;
    for (auto attr : functions) {
      auto name = mlir::cast<mlir::StringAttr>(attr).getValue();
      if (!llvm::is_contained(getSupplyFunctionNames(), name) ||
          !materialized.insert(name).second)
        return emitOpError(
            "materialized functions must be unique standard supply functions");
    }
    for (const auto &entry : required)
      if (!materialized.contains(entry.getKey()))
        return emitOpError("required functions must be materialized");
  }
  if (auto states = getStatesAttr()) {
    llvm::StringSet<> names;
    size_t tokens = 0;
    if (states.size() > 256)
      return emitOpError("power-state catalog exceeds 256 states");
    for (auto attr : states) {
      auto state = mlir::cast<PowerStateAttr>(attr);
      if (!names.insert(state.getName().getValue()).second)
        return emitOpError("duplicate power-state name");
      if (state.getCondition())
        tokens += state.getCondition().getTokens().size();
      if (state.getLogicCondition())
        tokens += state.getLogicCondition().getTokens().size();
    }
    if (tokens > 65536)
      return emitOpError("power-state catalog exceeds 65536 tokens");
    return verifyRefinements<PowerStateAttr>(*this, states, {"ON", "OFF"});
  }
  return mlir::success();
}
mlir::LogicalResult
UPFDomainOp::verifySymbolUses(mlir::SymbolTableCollection &symbols) {
  UPFDomainOp anonymousParent;
  if (auto ref = getAnonymousParentAttr()) {
    anonymousParent = symbols.lookupNearestSymbolFrom<UPFDomainOp>(*this, ref);
    if (!anonymousParent || anonymousParent == *this)
      return emitOpError(
          "anonymous domain requires a distinct physical parent domain");
    if (getElements().size() != 1)
      return emitOpError("anonymous domain requires one hard-macro root");
    // Strictly descending macro roots make anonymous parent chains acyclic
    // with a local check, avoiding a repeated walk of every ancestor chain.
    if (anonymousParent.getAnonymousParentAttr()) {
      if (anonymousParent.getElements().size() != 1)
        return emitOpError("anonymous parent requires one hard-macro root");
      auto path = mlir::cast<mlir::StringAttr>(getElements()[0]).getValue();
      auto parentPath =
          mlir::cast<mlir::StringAttr>(anonymousParent.getElements()[0])
              .getValue();
      if (path == parentPath || !isWithinPath(path, parentPath))
        return emitOpError(
            "anonymous parent must have a proper ancestor macro root");
    }
    if (getPowerAttr() != anonymousParent.getPowerAttr() ||
        getGroundAttr() != anonymousParent.getGroundAttr() ||
        getPrimaryAttr() != anonymousParent.getPrimaryAttr() ||
        getPoliciesAttr() != anonymousParent.getPoliciesAttr())
      return emitOpError("anonymous domain must share its parent's exact "
                         "primary supply and policies");
  }
  for (auto ref : {getPowerAttr(), getGroundAttr(), getInputAttr()})
    if (ref && !symbols.lookupNearestSymbolFrom<UPFSupplyOp>(*this, ref))
      return emitOpError("references an unknown supply root: ") << ref;
  if (auto ports = getSwitchInputsAttr())
    for (auto port : ports) {
      auto ref = mlir::dyn_cast<mlir::FlatSymbolRefAttr>(port.getValue());
      if (!ref || !symbols.lookupNearestSymbolFrom<UPFSupplyOp>(*this, ref))
        return emitOpError("references an unknown switch input supply root: ")
               << port.getValue();
    }
  if (auto supplies = getIsolationSuppliesAttr())
    for (auto ref : supplies.getAsRange<mlir::FlatSymbolRefAttr>())
      if (!symbols.lookupNearestSymbolFrom<UPFSupplySetOp>(*this, ref))
        return emitOpError("isolation references an unknown supply set: ")
               << ref;
  if (auto strategies = getIsolationStrategiesAttr())
    for (auto rule : strategies.getAsRange<IsolationStrategyAttr>())
      if (auto supplies = rule.getSupplies())
        for (auto supply : supplies.getAsRange<mlir::FlatSymbolRefAttr>())
          if (!symbols.lookupNearestSymbolFrom<UPFSupplySetOp>(*this, supply))
            return emitOpError("isolation references an unknown supply set: ")
                   << supply;
  if (auto strategies = getRepeaterStrategiesAttr())
    for (auto rule : strategies.getAsRange<RepeaterStrategyAttr>())
      if (!symbols.lookupNearestSymbolFrom<UPFSupplySetOp>(*this,
                                                          rule.getSupply()))
        return emitOpError("repeater references an unknown supply set: ")
               << rule.getSupply();
  if (auto supply = getSwitchSupplyAttr())
    if (!symbols.lookupNearestSymbolFrom<UPFSupplySetOp>(*this, supply))
      return emitOpError("switch references an unknown auxiliary supply set");
  // IEEE 1801-2018 5.3.3.2/6.10: strategy supply handles have a role distinct
  // from domain-wide auxiliary suppliers, even when their roots are shared.
  if (auto retentions = getRetentionsAttr()) {
    for (auto attribute : retentions) {
      auto retention = mlir::cast<RetentionAttr>(attribute);
      for (auto selector : retention.getElements())
        if (auto list = mlir::dyn_cast<mlir::FlatSymbolRefAttr>(selector))
          if (!symbols.lookupNearestSymbolFrom<UPFRetentionElementsOp>(*this,
                                                                       list))
            return emitOpError("retention references an unknown element list: ")
                   << list;
      if (auto primary = getPrimaryAttr();
          primary && primary.getValue().ends_with(".primary")) {
        std::string stem = primary.getValue().drop_back(8).str() + "." +
                           retention.getName().str();
        if (symbols.lookupNearestSymbolFrom<UPFSupplySetOp>(
                *this, mlir::FlatSymbolRefAttr::get(getContext(), stem)))
          return emitOpError(
              "retention strategy name conflicts with a domain supply handle");
      }
      for (auto ref :
           {retention.getRetentionSupply(), retention.getPrimarySupply()}) {
        auto set = symbols.lookupNearestSymbolFrom<UPFSupplySetOp>(*this, ref);
        if (!set)
          return emitOpError(
                     "retention references an unknown supply-set handle: ")
                 << ref;
        if (!set.getOwnerAttr() ||
            set.getOwnerAttr().getValue() != getSymName() ||
            set.getStrategyAttr() != retention.getName())
          return emitOpError("retention supply handles require matching domain "
                             "and strategy ownership");
      }
    }
  }
  if (auto primary = getPrimaryAttr()) {
    auto set = symbols.lookupNearestSymbolFrom<UPFSupplySetOp>(*this, primary);
    if (!set)
      return emitOpError("references an unknown primary supply set");
    if (set.getStrategyAttr())
      return emitOpError("domain primary cannot be a strategy-local handle");
    if (auto retentions = getRetentionsAttr())
      for (auto attribute : retentions) {
        auto retention = mlir::cast<RetentionAttr>(attribute);
        auto strategyPrimary = symbols.lookupNearestSymbolFrom<UPFSupplySetOp>(
            *this, retention.getPrimarySupply());
        for (auto function : getSupplyFunctionNames())
          if (strategyPrimary.getFunctions().get(function) !=
              set.getFunctions().get(function))
            return emitOpError(
                "retention primary handle must share the domain primary roots");
      }
    if (auto owner = set.getOwnerAttr();
        owner && owner.getValue() != getSymName() && !anonymousParent)
      return emitOpError("primary supply handle must be owned by this domain");
    llvm::StringSet<> applicable;
    llvm::DenseSet<mlir::Operation *> visited;
    llvm::SmallVector<UPFSupplySetOp> work{set};
    while (!work.empty()) {
      auto current = work.pop_back_val();
      if (!visited.insert(current.getOperation()).second)
        continue;
      bool otherPrimary = false;
      if (auto owner = current.getOwnerAttr()) {
        auto *domain = lookupDomain(symbols, *this, owner);
        if (!domain)
          return emitOpError("policy set references an unknown owning domain");
        otherPrimary =
            current != set && domainPrimary(domain) &&
            domainPrimary(domain).getValue() == current.getSymName();
      }
      if (!otherPrimary && !current.getStrategyAttr())
        applicable.insert(current.getSymName());
      if (auto links = current.getAssociatedAttr())
        for (auto attr : links) {
          auto next = symbols.lookupNearestSymbolFrom<UPFSupplySetOp>(
              *this, mlir::cast<mlir::FlatSymbolRefAttr>(attr));
          if (!next)
            return emitOpError("references an unknown associated policy set");
          work.push_back(next);
        }
    }
    if (auto policies = getPoliciesAttr()) {
      llvm::StringSet<> names;
      for (auto attr : policies) {
        auto ref = mlir::cast<mlir::FlatSymbolRefAttr>(attr);
        auto policy =
            symbols.lookupNearestSymbolFrom<UPFSupplySetOp>(*this, ref);
        if (!policy || !names.insert(ref.getValue()).second)
          return emitOpError("policies require unique supply-set references");
        if (policy.getStrategyAttr())
          return emitOpError(
              "strategy-local supply catalogs are not domain-wide policies");
        if (auto owner = policy.getOwnerAttr(); owner && ref != primary) {
          auto *domain = lookupDomain(symbols, *this, owner);
          if (!domain || domainPrimary(domain) == ref)
            return emitOpError("another domain's primary handle is not a "
                               "policy for this domain");
        }
        for (auto function : getSupplyFunctionNames())
          if (policy.getFunctions().get(function) !=
              set.getFunctions().get(function))
            return emitOpError("primary policies must have the same "
                               "corresponding function roots");
      }
      if (!names.contains(primary.getValue()))
        return emitOpError("policies must include the primary supply set");
      if (names.size() != applicable.size())
        return emitOpError(
            "primary policies must enumerate the applicable associated sets");
      for (auto &name : applicable)
        if (!names.contains(name.getKey()))
          return emitOpError(
              "primary policies must enumerate the applicable associated sets");
    } else if (applicable.size() > 1)
      return emitOpError(
          "associated primary supplies require an explicit policy list");
    if (set.getFunctions().get("power") != getPowerAttr() ||
        set.getFunctions().get("ground") != getGroundAttr())
      return emitOpError(
          "primary power and ground must match the supply-set functions");
    llvm::StringSet<> required;
    for (auto function : set.getRequired())
      required.insert(mlir::cast<mlir::StringAttr>(function).getValue());
    if (!required.contains("power") || !required.contains("ground"))
      return emitOpError(
          "primary supply set requires power and ground functions");
    for (auto &function : required) {
      auto ref = mlir::dyn_cast<mlir::FlatSymbolRefAttr>(
          set.getFunctions().get(function.getKey()));
      auto root = ref ? symbols.lookupNearestSymbolFrom<UPFSupplyOp>(*this, ref)
                      : UPFSupplyOp{};
      if (root && ref != getPowerAttr() && !root.getWritable() &&
          !root.getAlwaysOn())
        return emitOpError("required auxiliary functions must have independent "
                           "writable roots");
    }
  }
  // This runtime slice supports independent root drivers and one abstract
  // switch per domain (IEEE 1801-2018 9.1/9.2.2). Preserve that contract for
  // textual IR as well as Tcl: an HDL supply call must never write a computed
  // switch output, and a computed output cannot act as another root input.
  auto writable = [&](mlir::FlatSymbolRefAttr ref) {
    return symbols.lookupNearestSymbolFrom<UPFSupplyOp>(*this, ref)
        .getWritable();
  };
  auto source = [&](mlir::FlatSymbolRefAttr ref) {
    return writable(ref) ||
           symbols.lookupNearestSymbolFrom<UPFSupplyOp>(*this, ref)
               .getAlwaysOn();
  };
  if (auto input = getInputAttr()) {
    if (source(getPowerAttr()))
      return emitOpError("switch output supply root must not be writable");
    llvm::DenseSet<mlir::FlatSymbolRefAttr> computed;
    bool duplicateOutput = false;
    for (auto other : (*this)->getBlock()->getOps<UPFDomainOp>())
      if (other != *this && other.getInputAttr()) {
        computed.insert(other.getPowerAttr());
        duplicateOutput |= other.getPowerAttr() == getPowerAttr();
      }
    auto supplied = [&](mlir::FlatSymbolRefAttr ref) {
      return source(ref) || computed.contains(ref);
    };
    if (!supplied(input))
      return emitOpError(
          "switch input supply root must be writable or have a supplying switch");
    if (auto ports = getSwitchInputsAttr())
      for (auto port : ports)
        if (!supplied(mlir::cast<mlir::FlatSymbolRefAttr>(port.getValue())))
          return emitOpError(
              "switch input supply root must be writable or have a supplying switch");
    if (duplicateOutput)
      return emitOpError("multiple switches drive the same supply root");
  } else if (!source(getPowerAttr()) && !anonymousParent) {
    return emitOpError("direct domain power supply root must be writable");
  }
  if (getGroundAttr() && !source(getGroundAttr()))
    return emitOpError("primary ground supply root must be writable");
  return mlir::success();
}
void UPFDialect::initialize() {
  addAttributes<
#define GET_ATTRDEF_LIST
#include "talos/Dialect/UPF/UPFAttrs.cpp.inc"
      >();
  addOperations<
#define GET_OP_LIST
#include "talos/Dialect/UPF/UPFOps.cpp.inc"
      >();
}
mlir::LogicalResult UPFDomainOp::verify() {
  if (getAnonymousParentAttr() &&
      (getElements().size() != 1 || getInputAttr() || !getOn().empty() ||
       (getPartialAttr() && !getPartialAttr().empty()) || getOffAttr() ||
       (getErrorsAttr() && !getErrorsAttr().empty()) || getIsolationControl() ||
       getIsolationName() || getIsolationTop() || getClamp() != 0 ||
       getIsolationLatchClamp() || getIsolationSuppliesAttr() ||
       (getRetentionsAttr() && !getRetentionsAttr().empty()) || getAtomic() ||
       (getExcludedElementsAttr() && !getExcludedElementsAttr().empty())))
    return emitOpError("anonymous domain cannot define its own switch, "
                       "strategies, atomic extent or exclusions");
  if (getPoliciesAttr() && !getPrimaryAttr())
    return emitOpError(
        "primary policies require a primary supply-set reference");
  if (getRetentionsAttr() && !getRetentionsAttr().empty() && !getPrimaryAttr())
    return emitOpError(
        "retention strategies require a primary supply-set reference");
  for (auto selectors : {getElements(), getExcludedElementsAttr()})
    if (selectors)
      for (auto element : selectors)
        if (mlir::cast<mlir::StringAttr>(element).getValue().empty())
          return emitOpError("domain element must not be empty");
  llvm::StringSet<> isolationNames;
  if (auto strategies = getIsolationStrategiesAttr()) {
    if (getIsolationControl() || strategies.empty() || getAnonymousParentAttr())
      return emitOpError("typed isolation strategies require a physical domain "
                         "without a scalar isolation strategy");
    for (auto rule : strategies.getAsRange<IsolationStrategyAttr>())
      if (!isolationNames.insert(rule.getName().getValue()).second)
        return emitOpError("duplicate isolation strategy ") << rule.getName();
  }
  if (auto strategies = getRepeaterStrategiesAttr()) {
    if (auto name = getIsolationNameAttr())
      isolationNames.insert(name.getValue());
    if (strategies.empty() || getAnonymousParentAttr())
      return emitOpError("repeater strategies require a physical domain");
    for (auto rule : strategies.getAsRange<RepeaterStrategyAttr>())
      if (!isolationNames.insert(rule.getName().getValue()).second)
        return emitOpError("conflicting interface strategy name ")
               << rule.getName();
  }
  if (auto isolation = getIsolationControl(); isolation && isolation->empty())
    return emitOpError("isolation control must not be empty");
  if (auto top = getIsolationTop();
      top && (top->empty() || !getIsolationControl()))
    return emitOpError("isolation context requires a nonempty design top and "
                       "an isolation control");
  if (auto name = getIsolationName();
      name && (name->empty() || !getIsolationControl()))
    return emitOpError("isolation strategy name requires an isolation control");
  if ((!getIsolationDiffSupplyOnly() ||
       !getIsolationUseFunctionalEquivalence()) &&
      !getIsolationControl())
    return emitOpError("isolation supply filter requires an isolation control");
  if (getClamp() != 0 && getClamp() != 1)
    return emitOpError("isolation clamp must be zero or one");
  if (getIsolationLatchClamp() && (!getIsolationControl() || getClamp() != 0))
    return emitOpError(
        "latch isolation requires a control and excludes a numeric clamp");
  if (getIsolationSuppliesAttr() && !getIsolationControl())
    return emitOpError("isolation supplies require an isolation control");
  if (!getInputAttr() &&
      (!getOn().empty() || (getPartialAttr() && !getPartialAttr().empty()) ||
       getOffAttr() || (getErrorsAttr() && !getErrorsAttr().empty()) ||
       getSwitchLocationAttr() || getSwitchInputsAttr() ||
       getSwitchSupplyAttr() || getAcknowledgmentsAttr()))
    return emitOpError("switch conditions require an input supply root");
  if (auto acks = getAcknowledgmentsAttr(); acks && !acks.empty()) {
    if (!getSwitchSupplyAttr())
      return emitOpError("switch acknowledgment ports require a supply set");
    llvm::StringSet<> names;
    for (auto ack : acks.getAsRange<SwitchAcknowledgmentAttr>())
      if (!names.insert(ack.getName().getValue()).second)
        return emitOpError("duplicate switch acknowledgment port");
  }
  if (getInputAttr() == getPowerAttr())
    return emitOpError("switch input and output supply roots must differ");
  // IEEE 1801-2018 6.22: state names share one namespace for this switch.
  // Bound the combined inventory, not only each individual expression.
  llvm::SmallVector<SwitchStateAttr> states;
  auto ports = getSwitchInputsAttr();
  if (ports) {
    bool containsInput = false;
    for (auto port : ports) {
      auto supply = mlir::dyn_cast<mlir::FlatSymbolRefAttr>(port.getValue());
      if (!supply || port.getName().getValue().empty() ||
          supply == getPowerAttr())
        return emitOpError("requires valid, distinct switch input and output roots");
      containsInput |= supply == getInputAttr();
    }
    if (!containsInput || ports.size() < 2)
      return emitOpError("multiple switch inputs must include the input supply root");
  }
  auto addDriving = [&](mlir::Attribute attr) -> mlir::LogicalResult {
    auto state = mlir::cast<SwitchStateAttr>(attr);
    auto name = state.getInputPort();
    if (ports ? !name || !ports.get(name.getValue()) : bool(name))
      return emitOpError("on/partial state must select a declared switch input");
    states.push_back(state);
    return mlir::success();
  };
  for (auto attr : getOn())
    if (mlir::failed(addDriving(attr)))
      return mlir::failure();
  if (auto partial = getPartialAttr())
    for (auto attr : partial)
      if (mlir::failed(addDriving(attr)))
        return mlir::failure();
  if (auto off = getOffAttr()) {
    if (off.getInputPort())
      return emitOpError("off state cannot select a switch input");
    states.push_back(off);
  }
  if (auto errors = getErrorsAttr())
    for (auto attr : errors) {
      auto state = mlir::cast<SwitchStateAttr>(attr);
      if (state.getInputPort())
        return emitOpError("error state cannot select a switch input");
      states.push_back(state);
    }
  if (states.size() > 256)
    return emitOpError("power switch exceeds 256 states");
  llvm::StringSet<> names;
  size_t tokens = 0;
  for (auto state : states) {
    if (!names.insert(state.getName().getValue()).second)
      return emitOpError("duplicate power-switch state name: ")
             << state.getName();
    tokens += state.getCondition().getTokens().size();
    if (tokens > 65536)
      return emitOpError("power switch exceeds 65536 expression tokens");
  }
  if (auto retentions = getRetentionsAttr()) {
    if (retentions.size() > 256)
      return emitOpError("power domain exceeds 256 retention strategies");
    llvm::StringSet<> strategies;
    size_t tokens = 0;
    for (auto attribute : retentions) {
      auto retention = mlir::cast<RetentionAttr>(attribute);
      if (retention.getName().getValue() == "primary" ||
          getIsolationNameAttr() == retention.getName() ||
          isolationNames.contains(retention.getName().getValue()))
        return emitOpError("retention strategy name conflicts with another "
                           "object in the domain");
      if (!strategies.insert(retention.getName().getValue()).second)
        return emitOpError("duplicate retention strategy name");
      for (auto expression :
           {retention.getSaveCondition(), retention.getRestoreCondition(),
            retention.getCondition()})
        if (expression)
          tokens += expression.getTokens().size();
    }
    if (tokens > 65536)
      return emitOpError(
          "power domain exceeds 65536 retention expression tokens");
  }
  return mlir::success();
}

mlir::LogicalResult RetentionElementAttr::verify(
    llvm::function_ref<mlir::InFlightDiagnostic()> error, mlir::StringAttr path,
    RetentionElementKind kind) {
  if (!path || path.getValue().empty())
    return error() << "retention selector requires a nonempty HDL path";
  if (kind != RetentionElementKind::Signal &&
      kind != RetentionElementKind::Instance &&
      kind != RetentionElementKind::Process)
    return error() << "unsupported retention selector kind";
  return mlir::success();
}
mlir::LogicalResult RetentionTriggerAttr::verify(
    llvm::function_ref<mlir::InFlightDiagnostic()> error,
    ExpressionTokenAttr control, RetentionTriggerKind kind) {
  if (!control || control.getOpcode() != ExpressionOpcode::Control ||
      control.getWidth() != 1)
    return error()
           << "retention trigger requires a scalar HDL control reference";
  if (static_cast<unsigned>(kind) >
      static_cast<unsigned>(RetentionTriggerKind::Negedge))
    return error() << "unsupported retention trigger kind";
  return mlir::success();
}
mlir::LogicalResult RetentionAttr::verify(
    llvm::function_ref<mlir::InFlightDiagnostic()> error, mlir::StringAttr name,
    mlir::StringAttr scope, mlir::ArrayAttr elements, mlir::ArrayAttr excluded,
    mlir::FlatSymbolRefAttr retentionSupply,
    mlir::FlatSymbolRefAttr primarySupply, bool domainDefault, bool noRetention,
    RetentionTriggerAttr save, RetentionTriggerAttr restore,
    ExpressionAttr saveCondition, ExpressionAttr restoreCondition,
    ExpressionAttr condition, mlir::LocationAttr declaration,
    bool useRetentionAsPrimary, bool retentionSupplyCorrupt,
    bool saveRestoreCorrupt, mlir::StringAttr top) {
  if (!name || name.getValue().empty() || !scope || scope.getValue().empty())
    return error() << "retention strategy requires a name and execution scope";
  if (top && top.getValue().empty())
    return error() << "retention context top cannot be empty";
  if (top && !isWithinPath(scope.getValue(), top.getValue()))
    return error() << "retention scope must be within its context top";
  mlir::ArrayAttr selectorLists[] = {elements, excluded};
  for (auto [index, selectors] : llvm::enumerate(selectorLists)) {
    if (!selectors || selectors.size() > 4096)
      return error() << "retention selection exceeds 4096 elements";
    for (auto selector : selectors)
      if (!mlir::isa<RetentionElementAttr>(selector) &&
          !(index == 0 && mlir::isa<mlir::FlatSymbolRefAttr>(selector)))
        return error() << "retention selection requires typed HDL selectors";
  }
  if (domainDefault && !elements.empty())
    return error()
           << "default domain retention cannot also have explicit selectors";
  if (!retentionSupply || !primarySupply || retentionSupply == primarySupply)
    return error() << "retention strategy requires distinct primary and "
                      "retention handles";
  // 6.50/9.7.3: one or both event controls selects balloon style; otherwise
  // RTC is required for master/slave-alive retention. no_retention exempts it.
  if (!noRetention && !save && !restore && !condition)
    return error()
           << "retention requires a save/restore signal or retention condition";
  return mlir::success();
}

mlir::LogicalResult SwitchStateAttr::verify(
    llvm::function_ref<mlir::InFlightDiagnostic()> emitError,
    mlir::StringAttr name, ExpressionAttr condition,
    mlir::StringAttr inputPort) {
  if (!name || name.getValue().empty())
    return emitError() << "switch state requires a nonempty name";
  if (!condition)
    return emitError() << "switch state requires a Boolean expression";
  if (inputPort && inputPort.getValue().empty())
    return emitError() << "switch state input port must be nonempty";
  return mlir::success();
}
mlir::LogicalResult SwitchAcknowledgmentAttr::verify(
    llvm::function_ref<mlir::InFlightDiagnostic()> emitError,
    mlir::StringAttr name, ExpressionAttr expression, mlir::StringAttr target,
    mlir::IntegerAttr delayTicks, mlir::FloatAttr delayFemtoseconds) {
  if (!name || name.getValue().empty() || !expression)
    return emitError() << "acknowledgment requires a name and a Boolean value";
  if (target && target.getValue().empty())
    return emitError() << "acknowledgment target must be a nonempty path";
  if (delayTicks && delayFemtoseconds)
    return emitError() << "acknowledgment delay must use ticks or time units";
  if (delayTicks &&
      (delayTicks.getValue().getBitWidth() != 64 ||
       delayTicks.getValue().isNegative()))
    return emitError() << "acknowledgment tick delay must be nonnegative i64";
  if (delayFemtoseconds &&
      (!delayFemtoseconds.getType().isF64() ||
       !std::isfinite(delayFemtoseconds.getValueAsDouble()) ||
       delayFemtoseconds.getValueAsDouble() < 0))
    return emitError() << "acknowledgment time delay must be finite and nonnegative";
  return mlir::success();
}

mlir::LogicalResult ExpressionTokenAttr::verify(
    llvm::function_ref<mlir::InFlightDiagnostic()> emitError,
    ExpressionOpcode opcode, mlir::StringAttr control, mlir::IntegerAttr value,
    mlir::IntegerAttr unknown, bool isSigned, bool fill, unsigned width,
    unsigned sourceWidth, unsigned offset) {
  if (opcode == ExpressionOpcode::Control) {
    if (!control || control.getValue().empty() || value || unknown || fill)
      return emitError() << "control token requires a nonempty path only";
    if (!width || sourceWidth > 4096 || width > sourceWidth ||
        offset > sourceWidth - width)
      return emitError()
             << "control selection must fit a source of 1..4096 bits";
    return mlir::success();
  }
  if (width != 1 || sourceWidth != 1 || offset != 0)
    return emitError() << "only control tokens carry selection dimensions";
  if (opcode == ExpressionOpcode::Constant) {
    if (control || !value || !unknown || value.getType() != unknown.getType())
      return emitError()
             << "constant requires equally typed value/unknown planes";
    auto type = mlir::dyn_cast<mlir::IntegerType>(value.getType());
    if (!type || !type.isSignless() || !type.getWidth() ||
        type.getWidth() > 4096)
      return emitError() << "constant requires signless planes of 1..4096 bits";
    if (fill && (type.getWidth() != 1 || isSigned))
      return emitError() << "fill constant requires one unsigned bit";
    return mlir::success();
  }
  if (control || value || unknown || isSigned || fill)
    return emitError() << "expression operator cannot carry an operand";
  if (static_cast<unsigned>(opcode) >
      static_cast<unsigned>(ExpressionOpcode::Or))
    return emitError() << "invalid expression opcode";
  return mlir::success();
}

static mlir::LogicalResult
verifyExpression(llvm::function_ref<mlir::InFlightDiagnostic()> emitError,
                 mlir::ArrayAttr tokens, bool allowStateReferences) {
  // IEEE 1801-2018 5.4: preserve the expression and every referenced object,
  // including operands masked by constants (the unknown rule in 6.22).
  if (!tokens || tokens.empty() || tokens.size() > 4096)
    return emitError() << "expression requires 1..4096 postfix tokens";
  struct State {
    unsigned height, width;
    bool boolean;
  };
  llvm::SmallVector<State> stack;
  for (auto attribute : tokens) {
    if (allowStateReferences && mlir::isa<StateReferenceAttr>(attribute)) {
      stack.push_back({1, 1, true});
      continue;
    }
    auto token = mlir::dyn_cast<ExpressionTokenAttr>(attribute);
    if (!token)
      return emitError() << "expression contains a non-token attribute";
    auto opcode = token.getOpcode();
    if (opcode == ExpressionOpcode::Control ||
        opcode == ExpressionOpcode::Constant) {
      unsigned width = opcode == ExpressionOpcode::Control
                           ? token.getWidth()
                           : token.getValue().getValue().getBitWidth();
      bool boolean = width == 1 || (opcode == ExpressionOpcode::Constant &&
                                    token.getUnknown().getValue().isZero() &&
                                    token.getValue().getValue().ule(1));
      stack.push_back({1, width, boolean});
      continue;
    }
    unsigned arity =
        opcode == ExpressionOpcode::Not || opcode == ExpressionOpcode::BitNot
            ? 1
            : 2;
    if (stack.size() < arity)
      return emitError() << "expression postfix stack underflow";
    State state = stack.pop_back_val();
    bool logical = opcode == ExpressionOpcode::Not ||
                   opcode == ExpressionOpcode::And ||
                   opcode == ExpressionOpcode::Or;
    if (logical && !state.boolean)
      return emitError()
             << "wide Boolean value requires an explicit comparison";
    if (arity == 2) {
      State left = stack.pop_back_val();
      if (logical && !left.boolean)
        return emitError()
               << "wide Boolean value requires an explicit comparison";
      state.height = std::max(state.height, left.height);
      state.width = std::max(state.width, left.width);
    }
    if (++state.height > 256)
      return emitError() << "expression tree exceeds 256 levels";
    if (opcode != ExpressionOpcode::BitNot &&
        opcode != ExpressionOpcode::BitAnd &&
        opcode != ExpressionOpcode::BitXor && opcode != ExpressionOpcode::BitOr)
      state.width = 1;
    state.boolean = state.width == 1;
    stack.push_back(state);
  }
  if (stack.size() != 1)
    return emitError() << "expression must produce exactly one value";
  // 5.4 defines Boolean values as 0/1. Keep wider SV values usable beneath
  // explicit comparisons without guessing how a bare wide result is coerced.
  if (!stack.back().boolean)
    return emitError() << "wide Boolean value requires an explicit comparison";
  return mlir::success();
}
mlir::LogicalResult
ExpressionAttr::verify(llvm::function_ref<mlir::InFlightDiagnostic()> emitError,
                       mlir::ArrayAttr tokens) {
  return verifyExpression(emitError, tokens, /*allowStateReferences=*/false);
}
mlir::LogicalResult
StateLogicAttr::verify(llvm::function_ref<mlir::InFlightDiagnostic()> emitError,
                       mlir::ArrayAttr tokens) {
  return verifyExpression(emitError, tokens, /*allowStateReferences=*/true);
}
} // namespace talos::upf
