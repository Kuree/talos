// Tcl executes the language; this file implements UPF commands and design
// lookup.
#include "BooleanExpression.h"
#include "ControlReference.h"
#include "ControlValue.h"
#include "DesignAttributes.h"
#include "DesignQuery.h"
#include "HDLSupplyType.h"
#include "SupplyExpression.h"
#include "SupplyNetwork.h"
#include "SupplyRelations.h"
#include "mlir/IR/Builders.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/OwningOpRef.h"
#include "mlir/IR/SymbolTable.h"
#include "mlir/IR/Verifier.h"
#include "talos/Dialect/Slang/SlangOps.h"
#include "talos/Dialect/UPF/UPFOps.h"
#include "talos/Frontend/UPF.h"
#include "llvm/ADT/IntEqClasses.h"
#include "llvm/ADT/STLFunctionalExtras.h"
#include "llvm/ADT/ScopeExit.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/Path.h"
#include <cmath>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <variant>
#include <vector>
#ifdef TALOS_ENABLE_UPF
#include "SaveIntent.h"
#include <tcl.h>
#endif
using namespace mlir;
using llvm::StringRef;
namespace talos {
#ifdef TALOS_ENABLE_UPF
namespace {
struct Retention {
  std::string name, scope, top, retentionSupply, primarySupply;
  std::map<std::string, Attribute> elements, excluded;
  bool hasElements = false, noRetention = false, useRetentionAsPrimary = false;
  std::optional<bool> retentionSupplyCorrupt, saveRestoreCorrupt;
  upf::RetentionTriggerAttr save, restore;
  upf::ExpressionAttr saveCondition, restoreCondition, condition;
  std::optional<Location> location;
  uint64_t sourceOrdinal = 0;
};
struct RetentionEdit {
  Retention intent;
  bool update = false;
  std::string supplier;
};
struct RetentionElements {
  std::string scope;
  std::map<std::string, Attribute> elements, excluded;
  std::optional<upf::RetentionFilter> appliesTo;
  upf::RetentionPurpose purpose = upf::RetentionPurpose::Required;
  bool transitive = true;
  std::optional<Location> location;
};
struct IsolationEdit {
  std::string name, scope, top, control;
  std::optional<Location> location;
  std::optional<std::vector<std::string>> supplies;
  std::optional<SmallVector<Attribute>> elements;
  SmallVector<Attribute> excluded;
  bool high = true, diffSupplyOnly = true, useFunctionalEquivalence = true;
  bool noIsolation = false, update = false, latchClamp = false;
  int64_t clamp = 0;
};
struct RepeaterEdit {
  std::string name, supply;
  std::optional<SmallVector<Attribute>> elements;
  SmallVector<Attribute> excluded;
  bool update = false;
};
using StrategyEdit = std::variant<RetentionEdit, IsolationEdit, RepeaterEdit>;
struct CompositeStrategyEdit {
  std::string domain;
  StrategyEdit edit;
  std::set<std::string> applied;
};
struct Domain {
  std::string name, scope, switchOutput;
  std::string outputPort;
  std::vector<std::pair<std::string, SupplyObject>> switchInputs;
  std::optional<SupplyObject> outputSupply;
  std::string primary;
  std::map<std::string, IsolationEdit> isolations;
  std::map<std::string, RepeaterEdit> repeaters;
  SmallVector<Attribute> on, partial, errors;
  upf::SwitchStateAttr off;
  std::vector<std::string> elements, excluded, subdomains;
  bool hasElements = false, hasExcluded = false, atomic = false,
       composite = false;
  bool primaryAssociated = false;
  std::optional<Location> location;
  std::optional<Location> switchLocation;
  std::string switchSupply;
  SmallVector<Attribute> acknowledgments;
  std::map<std::string, Retention> retentions;
};
struct SupplySet {
  std::string scope;
  bool handle = false;
  std::map<std::string, SupplyObject> functions;
  std::set<std::string> required;
  std::optional<std::string> updateScope;
  std::optional<Location> location;
  struct State {
    std::optional<SupplyExpression> condition;
    upf::ExpressionAttr logicCondition;
    StringAttr abstractState;
    std::optional<Location> location;
    upf::Simstate simstate = upf::Simstate::Unspecified;
    bool illegal = false;

    size_t tokenCount() const {
      return (condition ? condition->tokens.size() : 0) +
             (logicCondition ? logicCondition.getTokens().size() : 0);
    }
  };
  std::map<std::string, State> states;
  std::optional<std::string> stateScope;
  bool complete = false;
  std::string owner;
  std::string strategy;
  std::string binding;
  bool explicitStrategySupply = false;
  bool privateSupplier = false;
};
struct DomainNet {
  std::string scope, owner, resolution;
  std::set<std::string> domains;
};
struct SupplyEquivalenceDeclaration {
  upf::SupplyEquivalenceKind kind = upf::SupplyEquivalenceKind::Electrical;
  std::vector<std::string> sets;
  std::vector<SupplyObject> supplies;
  std::optional<Location> location;
};
struct SupplyVariationDeclaration {
  std::vector<SupplyObject> supplies;
  double low, high;
  Location location;
};
struct SupplyCorrelationDeclaration {
  std::vector<SupplyObject> supplies;
  Location location;
};
struct StateTransition {
  std::optional<std::vector<std::string>> from, to;
  std::vector<std::pair<std::string, std::string>> paired;
  bool illegal = false;
};
struct SupplySetConnection {
  Location location;
  std::string set, scope, top;
  std::optional<std::vector<std::string>> elements;
  std::vector<std::string> excluded;
  std::map<std::string, llvm::StringSet<>> roles;
  bool transitive = true;
};
struct ReplayDeclaration {
  Location location;
  ArrayAttr elements, excluded;
  FlatSymbolRefAttr domain, controller;
  bool transitive;
  StringAttr model;
};
struct StateGroup {
  std::string scope;
  Location location;
  std::optional<std::string> stateScope;
  std::map<std::string, upf::GroupStateAttr> states;
  bool complete = false;
  std::string domain;
};
struct TransitionCatalog {
  std::string scope;
  std::map<std::string, StateTransition> transitions;
  bool complete = false;
  Location location;
};
struct Session {
  ModuleOp module;
  Tcl_Interp *interp;
  bool allowHDLExpressions;
  DesignQuery queries;
  upf_detail::SavedIntent savedIntent;
  std::vector<std::string> scopedLoads;
  std::unique_ptr<DesignAttributes> attributes;
  bool attributesValid = false;
  struct ReferenceFrame {
    std::string scope, top, failure;
    std::optional<Location> location;
    SmallVector<DesignAttributes::Reference> references;
  };
  mutable std::vector<ReferenceFrame> referenceFrames;
  std::optional<upf::PartialOnTranslation> partialOnTranslation;
  std::string top, scope, file, designModule;
  std::set<std::string> contexts;
  std::map<std::string, Operation *> objects;
  std::map<std::string, Domain> domains;
  std::map<std::string, RetentionElements> retentionElements;
  std::set<std::string> nets, supplyPorts, switches;
  std::set<std::string> hdlNets, hdlPorts, confirmedHDLNets, confirmedHDLPorts;
  // IEEE 1801-2018 6.24.1: ownership and -reuse availability belong to a
  // declared net, not the resolved electrical root shared with other objects.
  std::map<std::string, DomainNet> domainNets;
  SupplyPorts supplyPortInfo;
  SupplyBindings supplyBindings;
  std::map<std::string, SupplySet> supplySets;
  std::vector<std::pair<std::string, std::string>> setAssociations;
  std::vector<SupplyEquivalenceDeclaration> supplyEquivalences;
  std::vector<SupplyVariationDeclaration> supplyVariations;
  std::vector<SupplyCorrelationDeclaration> supplyCorrelations;
  std::map<std::string, TransitionCatalog> transitionCatalogs;
  std::map<std::string, StateGroup> stateGroups;
  SmallVector<ReplayDeclaration> replayDeclarations;
  SmallVector<SupplySetConnection> supplySetConnections;
  llvm::StringSet<> connectedHDLPorts;
  size_t supplyEquivalenceCost = 0;
  std::vector<CompositeStrategyEdit> compositeStrategies;
  size_t compositeStrategyCost = 0;
  uint64_t strategyOrdinal = 0;
  std::set<std::string> declaredHDLNames;
  Session(ModuleOp module, Tcl_Interp *interp, bool allowHDLExpressions)
      : module(module), interp(interp),
        allowHDLExpressions(allowHDLExpressions), queries(module) {
    std::set<std::string> tops;
    SymbolTableCollection symbols;
    auto hdlSupplyType = findUPFSupplyTypedef(module);
    module.walk([&](Operation *op) {
      for (Operation *owner = op; owner; owner = owner->getParentOp())
        if (auto inactive = owner->getAttrOfType<BoolAttr>("is_uninstantiated");
            inactive && inactive.getValue())
          return;
      auto path = op->getAttrOfType<StringAttr>("hierarchical_name");
      // IEEE 1801-2018 6.24.4 (upf.txt:8149-8153) places implemented
      // supply declarations in the HDL instance scope. Slang can give a
      // procedural local an instance-like path. Use declaration ownership
      // so name uniqueness applies within each scope (5.3.3.2, 3657-3658).
      if (isa<slangir::VariableSymbolOp>(op) &&
          isProceduralHDLDeclaration(op))
        return;
      if (path)
        declaredHDLNames.insert(path.str());
      StringRef kind = op->getName().getStringRef();
      if (path && isa<slangir::VariableSymbolOp, slangir::PortSymbolOp>(op) &&
          op->getParentOfType<slangir::InstanceSymbolOp>() &&
          isHDLSupplyObject(module, op, hdlSupplyType, symbols)) {
        if (kind == "slang.symbol.port") {
          if (auto direction = op->getAttrOfType<IntegerAttr>("direction");
              direction && direction.getInt() >= 0 && direction.getInt() <= 2) {
            hdlPorts.insert(path.str());
            supplyPortInfo.try_emplace(
                path.str(), SupplyPort{static_cast<SupplyPort::Direction>(
                                           direction.getInt()),
                                       false});
          }
        } else if (kind == "slang.symbol.variable") {
          hdlNets.insert(path.str());
        }
      }
      if (!path ||
          (kind != "slang.symbol.instance" &&
           kind != "slang.symbol.generate_block" &&
           kind != "slang.symbol.variable" && kind != "slang.symbol.net" &&
           kind != "slang.symbol.port" &&
           !(kind == "slang.symbol.statement_block" && queries.process(path))))
        return;
      if (kind != "slang.symbol.port" || !objects.count(path.str()))
        objects[path.str()] = op;
      if (op->getName().getStringRef() == "slang.symbol.instance" &&
          queries.isTop(path)) {
        tops.insert(path.str());
      }
    });
    // IEEE 1801-2018 6.24.4 (upf.txt:8149-8153): each HDL declaration
    // contributes one supply. The port and its internal HDL signal are
    // two views of the same declared object.
    for (auto it = hdlPorts.begin(); it != hdlPorts.end();) {
      if (hdlNets.erase(*it)) {
        ++it;
      } else {
        supplyPortInfo.erase(*it);
        it = hdlPorts.erase(it);
      }
    }
    nets.insert(hdlNets.begin(), hdlNets.end());
    supplyPorts.insert(hdlPorts.begin(), hdlPorts.end());
    module.walk([&](slangir::PortConnectionOp connector) {
      auto kind = connector.getProvenance();
      if (hdlPorts.count(connector.getFormalPath().str()) &&
          kind != slangir::PortConnectionKind::Omitted &&
          kind != slangir::PortConnectionKind::ExplicitOpen)
        connectedHDLPorts.insert(connector.getFormalPath());
    });
    if (tops.size() == 1)
      top = *tops.begin();
    scope = top;
    if (!top.empty())
      contexts.insert(top);
    attributes = std::make_unique<DesignAttributes>(module, objects, queries);
    attributesValid = succeeded(attributes->initialize());
  }
  int error(const llvm::Twine &message) {
    Tcl_SetObjResult(interp, Tcl_NewStringObj(message.str().c_str(), -1));
    Tcl_SetErrorCode(interp, "TALOS", "UPF", nullptr);
    return TCL_ERROR;
  }
  std::string resolve(StringRef name) const {
    if (name == "." || name.empty())
      return scope;
    std::string result;
    if (name.starts_with('/'))
      result = top + "." + name.drop_front().str();
    else
      result = scope.empty() ? name.str() : scope + "." + name.str();
    for (char &ch : result)
      if (ch == '/')
        ch = '.';
    if (name == "/")
      result = top;
    return result;
  }
  // IEEE 1801-2018 5.3.3.4: '/' is relative to the current design-top instance.
  std::string rooted(StringRef path) const { return queries.rooted(path, top); }
  std::string model(StringRef instance) const {
    auto found = objects.find(instance.str());
    if (found != objects.end())
      if (auto name =
              found->second->getAttrOfType<StringAttr>("referenced_path"))
        return name.str();
    return {};
  }
  // IEEE 1801-2018 5.3.2 constrains UPF identifiers independently of Tcl
  // strings.
  bool identifier(StringRef name) {
    if (name.empty()) {
      error("UPF identifier must not be empty");
      return false;
    }
    const char *cursor = name.data(), *end = cursor + name.size();
    bool first = true;
    while (cursor < end) {
      Tcl_UniChar code;
      int count = Tcl_UtfToUniChar(cursor, &code);
      if (count <= 0 || count > end - cursor ||
          (first ? !Tcl_UniCharIsAlpha(code)
                 : !(Tcl_UniCharIsAlnum(code) || code == '_'))) {
        error("invalid UPF identifier: " + name);
        return false;
      }
      cursor += count;
      first = false;
    }
    return true;
  }
  Location declarationLocation() const {
    if (!referenceFrames.empty() && referenceFrames.back().location)
      return *referenceFrames.back().location;
    // Preserve the UPF call site for later MLIR elaboration diagnostics,
    // including commands invoked through Tcl procedures and source libraries.
    Tcl_InterpState saved = Tcl_SaveInterpState(interp, TCL_OK);
    std::string path = file;
    int line = 1;
    if (Tcl_EvalEx(interp, "info frame -1", -1, TCL_EVAL_DIRECT) == TCL_OK) {
      Tcl_Obj *frame = Tcl_GetObjResult(interp);
      for (const char *field : {"file", "line"}) {
        Tcl_Obj *key = Tcl_NewStringObj(field, -1), *value = nullptr;
        Tcl_IncrRefCount(key);
        if (Tcl_DictObjGet(interp, frame, key, &value) == TCL_OK && value) {
          if (StringRef(field) == "file")
            path = Tcl_GetString(value);
          else
            (void)Tcl_GetIntFromObj(interp, value, &line);
        }
        Tcl_DecrRefCount(key);
      }
    }
    Tcl_RestoreInterpState(interp, saved);
    Location result =
        FileLineColLoc::get(module->getContext(), path, std::max(1, line), 1);
    if (!referenceFrames.empty())
      referenceFrames.back().location = result;
    return result;
  }
  std::string object(StringRef name) const {
    std::string result = queries.resolve(name, scope, top);
    // Preserve the existing dotted-HDL extension for unambiguous names.
    if (!objects.count(result))
      result = resolve(name);
    if (!objects.count(result))
      return {};
    if (attributes)
      if (auto macro = attributes->boundary(result, top); !macro.empty()) {
        if (!referenceFrames.empty())
          referenceFrames.back().failure =
              "HDL reference crosses macro terminal boundary: " + result;
        return {};
      }
    if (!referenceFrames.empty())
      referenceFrames.back().references.push_back(
          {result, scope, top, declarationLocation(), false});
    return result;
  }
  std::string key(StringRef name) const { return resolve(name); }
  // Terminal visibility belongs to the UPF object's stored creation scope,
  // not to the spelling of its name or of a selected supply-set field.
  // Public topmost objects can be referenced, but cannot be refined by an
  // ancestor context (4.9.2.3). Compiler-internal lookups have no Tcl frame.
  bool accessScope(StringRef owner, bool mutation = false) const {
    if (referenceFrames.empty())
      return true;
    if (!attributes->boundary(owner, top, mutation).empty()) {
      referenceFrames.back().failure =
          (Twine(mutation ? "UPF refinement" : "UPF reference") +
           " crosses macro terminal boundary: " + owner)
              .str();
      return false;
    }
    referenceFrames.back().references.push_back(
        {owner.str(), scope, top, declarationLocation(), mutation});
    return true;
  }
  bool creationScope(StringRef path) {
    if (auto macro = attributes->boundary(path, top, true); !macro.empty()) {
      error("cannot create UPF objects inside a macro from an ancestor "
            "context: " +
            path);
      return false;
    }
    if (!referenceFrames.empty())
      referenceFrames.back().references.push_back(
          {path.str(), scope, top, declarationLocation(), true});
    auto found = objects.find(path.str());
    if (found != objects.end() && found->second->getName().getStringRef() ==
                                      "slang.symbol.generate_block") {
      error("cannot create UPF objects in a generate block (IEEE 1801-2018 "
            "clause 3)");
      return false;
    }
    return true;
  }
  std::string supplySetKey(StringRef name) const {
    // 5.3.3.3/.5: '/' separates HDL scopes; dots select UPF object fields.
    // Keeping those separators distinct also avoids a collision between
    // SS.power in this scope and the net power in an HDL instance named SS.
    size_t slash = name.rfind('/');
    StringRef local =
        slash == StringRef::npos ? name : name.drop_front(slash + 1);
    std::string owner =
        slash == StringRef::npos
            ? scope
            : resolve(slash == 0 ? StringRef("/") : name.take_front(slash));
    std::string result =
        (owner.empty() ? std::string{} : absoluteSupplyHandle(owner)) + "/" +
        local.str();
    if (auto found = supplySets.find(result); found != supplySets.end())
      if (!accessScope(found->second.scope))
        return {};
    return result;
  }
  std::optional<SupplyObject> supply(StringRef name,
                                     bool allowPort = false) const {
    std::string path = key(name);
    size_t slash = name.rfind('/');
    StringRef local = name.drop_front(slash == StringRef::npos ? 0 : slash + 1);
    if (allowPort && !local.contains('.') && supplyPorts.count(path) &&
        accessScope(StringRef(path).rsplit('.').first))
      return SupplyObject{SupplyObject::Port, path,
                          StringRef(path).rsplit('.').first.str()};
    if (nets.count(path) && !local.contains('.') &&
        accessScope(StringRef(path).rsplit('.').first))
      return SupplyObject{SupplyObject::Net, path,
                          StringRef(path).rsplit('.').first.str()};
    auto parts = name.rsplit('.');
    if (parts.first != name &&
        llvm::is_contained(upf::getSupplyFunctionNames(), parts.second)) {
      auto found = supplySets.find(supplySetKey(parts.first));
      if (found != supplySets.end())
        return SupplyObject{SupplyObject::Function,
                            found->first + "." + parts.second.str(),
                            found->second.scope};
    }
    return std::nullopt;
  }
  SupplyObject function(StringRef set, StringRef name) const {
    return {SupplyObject::Function, (set + "." + name).str(),
            supplySets.at(set.str()).scope};
  }
  SupplyEquivalences declaredElectricalSupplies() const {
    SupplyEquivalences result;
    for (const auto &declaration : supplyEquivalences) {
      if (declaration.kind != upf::SupplyEquivalenceKind::Electrical)
        continue;
      if (!declaration.sets.empty()) {
        for (const auto &set : ArrayRef(declaration.sets).drop_front())
          for (StringRef field : upf::getSupplyFunctionNames())
            result.emplace_back(function(declaration.sets.front(), field),
                                function(set, field));
      } else
        for (const auto &supply : ArrayRef(declaration.supplies).drop_front())
          result.emplace_back(declaration.supplies.front(), supply);
    }
    return result;
  }
  void emitSupplyEquivalences(
      OpBuilder &builder, Location fallback,
      llvm::function_ref<FlatSymbolRefAttr(const SupplyObject &)> symbol)
      const {
    for (const auto &declaration : supplyEquivalences) {
      SmallVector<Attribute> objects;
      if (!declaration.sets.empty())
        for (const auto &name : declaration.sets)
          objects.push_back(FlatSymbolRefAttr::get(builder.getContext(), name));
      else
        for (const auto &supply : declaration.supplies)
          objects.push_back(symbol(supply));
      upf::UPFSupplyEquivalenceOp::create(
          builder, declaration.location.value_or(fallback),
          builder.getArrayAttr(objects), declaration.kind);
    }
  }
  FailureOr<std::set<unsigned>>
  anonymousRetentionRoots(const ResolvedSupplies &supplies,
                          const SupplyFunctions &functions,
                          const SupplyEquivalences &equivalences) {
    std::string supplyError;
    size_t work = 0;
    auto charge = [&](size_t count) {
      if (count > 1048576 - work)
        return false;
      work += count;
      return true;
    };
    auto exhausted = [&]() -> FailureOr<std::set<unsigned>> {
      module.emitError(
          "anonymous retention supply analysis exceeds 1048576 work units");
      return failure();
    };
    if (!charge(supplySets.size() * 2 + setAssociations.size()))
      return exhausted();
    std::map<std::string, unsigned> indices;
    for (const auto &[name, set] : supplySets)
      indices[name] = indices.size();
    llvm::IntEqClasses associations(indices.size());
    for (const auto &[a, b] : setAssociations)
      associations.join(indices.at(a), indices.at(b));
    associations.compress();
    associations.uncompress();
    SmallVector<bool> namedSupplier(indices.size(), false);
    for (const auto &[name, set] : supplySets)
      if (!set.handle)
        namedSupplier[associations.findLeader(indices.at(name))] = true;
    SupplyAliasClasses originalSupplyAliases;
    if (!declaredElectricalSupplies().empty()) {
      auto original = classifySupplyAliases(
          nets, supplyPortInfo, functions, supplyBindings, equivalences,
          [&](const llvm::Twine &message) { supplyError = message.str(); });
      if (failed(original)) {
        module.emitError() << supplyError;
        return failure();
      }
      originalSupplyAliases = std::move(*original);
    }
    std::vector<std::set<unsigned>> anonymousCandidates;
    std::set<unsigned> originalAnonymousRoots;
    for (auto &[domainName, domain] : domains)
      for (auto &[name, retention] : domain.retentions) {
        auto &handle = supplySets.at(retention.retentionSupply);
        if (!handle.functions.empty() || handle.explicitStrategySupply)
          continue;
        if (!charge(19))
          return exhausted();
        // Whole-set association to a named supplier replaces the anonymous
        // assumption. Cache components once: downstream handle consumers must
        // not cause one graph walk per retention strategy.
        if (namedSupplier[associations.findLeader(
                indices.at(retention.retentionSupply))])
          continue;
        std::set<unsigned> roots;
        for (StringRef function : upf::getSupplyFunctionNames())
          roots.insert(supplies.functions.at(retention.retentionSupply + "." +
                                             function.str()));
        if (llvm::any_of(roots, [&](unsigned root) {
              return supplies.roots[root].explicitSource;
            }))
          continue;
        anonymousCandidates.push_back(std::move(roots));
        if (!originalSupplyAliases.empty())
          for (StringRef function : upf::getSupplyFunctionNames())
            originalAnonymousRoots.insert(originalSupplyAliases.at(
                {SupplyObject::Function,
                 retention.retentionSupply + "." + function.str()}));
      }
    // A named consumer of any anonymous source retains that source's
    // provenance, including when a declaration connects two anonymous retention
    // supplies. Only an independently supplied original identity introduced
    // by 6.44 can defeat the assumption. Index those identities once, before
    // marking roots.
    std::set<unsigned> namedSupplierRoots;
    if (!originalSupplyAliases.empty())
      for (const auto &[name, set] : supplySets) {
        if (!charge(7))
          return exhausted();
        if (!set.handle)
          for (StringRef function : upf::getSupplyFunctionNames()) {
            std::string path = name + "." + function.str();
            if (!originalAnonymousRoots.count(
                    originalSupplyAliases.at({SupplyObject::Function, path})))
              namedSupplierRoots.insert(supplies.functions.at(path));
          }
      }
    std::set<unsigned> anonymousRoots;
    for (const auto &roots : anonymousCandidates) {
      if (!charge(roots.size()))
        return exhausted();
      if (llvm::any_of(roots, [&](unsigned root) {
            return namedSupplierRoots.count(root);
          }))
        continue;
      // 6.50/9.7.1: an unspecified verification retention supply is anonymous
      // and always on. It has real shared values, so queries and policy
      // evaluation agree; HDL cannot turn this assumed supply off.
      anonymousRoots.insert(roots.begin(), roots.end());
    }
    return anonymousRoots;
  }
  int validateCurrentEquivalenceConstraints() {
    SupplyFunctions functions;
    SupplyEquivalences links;
    std::map<std::string, unsigned> sets;
    for (const auto &[name, set] : supplySets) {
      sets[name] = sets.size();
      for (StringRef field : upf::getSupplyFunctionNames())
        functions[name + "." + field.str()] = set.scope;
      for (const auto &[field, object] : set.functions)
        links.emplace_back(function(name, field), object);
    }
    llvm::IntEqClasses setInterchangeable(sets.size());
    for (const auto &[a, b] : setAssociations) {
      setInterchangeable.join(sets.at(a), sets.at(b));
      for (StringRef field : upf::getSupplyFunctionNames())
        links.emplace_back(function(a, field), function(b, field));
    }
    auto electrical = declaredElectricalSupplies();
    links.insert(links.end(), electrical.begin(), electrical.end());
    std::string failureMessage;
    auto aliases = classifySupplyAliases(
        nets, supplyPortInfo, functions, supplyBindings, links,
        [&](const llvm::Twine &message) { failureMessage = message.str(); });
    if (failed(aliases))
      return error(failureMessage);
    auto id = [&](const SupplyObject &object) {
      return aliases->at({object.kind, object.path});
    };
    // IEEE 1801-2018 6.54 (upf.txt:12120-12124) shares a range across
    // electrically equivalent supplies and diagnoses contradictory ranges.
    std::map<unsigned, std::pair<double, double>> ranges;
    for (const auto &declaration : supplyVariations) {
      auto range = std::pair{declaration.low, declaration.high};
      for (const auto &supply : declaration.supplies) {
        auto [existing, inserted] = ranges.try_emplace(id(supply), range);
        if (!inserted && existing->second != range)
          return error(
              "conflicting variation for electrically equivalent supplies");
      }
    }
    llvm::IntEqClasses interchangeable(aliases->size());
    size_t work = aliases->size();
    std::set<unsigned> computed;
    for (const auto &[name, domain] : domains) {
      if (domain.switchInputs.empty())
        continue;
      if (++work > 1048576)
        return error(
            "current supply relation validation exceeds 1048576 work units");
      unsigned output = aliases->at({SupplyObject::Port, domain.outputPort});
      for (const auto &[port, input] : domain.switchInputs)
        if (id(input) == output)
          return error("power-switch input and output cannot be declared "
                       "electrically equivalent");
      if (!computed.insert(output).second)
        return error("declared electrical equivalence merges distinct computed "
                     "switch supply sources");
    }
    for (const auto &declaration : supplyEquivalences) {
      if (declaration.kind == upf::SupplyEquivalenceKind::Functional)
        continue;
      if (!declaration.sets.empty()) {
        for (const auto &name : ArrayRef(declaration.sets).drop_front()) {
          setInterchangeable.join(sets.at(declaration.sets.front()),
                                  sets.at(name));
          for (StringRef field : upf::getSupplyFunctionNames()) {
            if (++work > 1048576)
              return error("current supply relation validation exceeds 1048576 "
                           "work units");
            interchangeable.join(id(function(declaration.sets.front(), field)),
                                 id(function(name, field)));
          }
        }
      } else
        for (const auto &supply : ArrayRef(declaration.supplies).drop_front()) {
          if (++work > 1048576)
            return error("current supply relation validation exceeds 1048576 "
                         "work units");
          interchangeable.join(id(declaration.supplies.front()), id(supply));
        }
    }
    for (const auto &declaration : supplyEquivalences) {
      if (declaration.kind != upf::SupplyEquivalenceKind::Functional)
        continue;
      std::set<unsigned> positiveSets, positiveRoots;
      std::set<SmallVector<unsigned>> completeFunctions;
      for (const auto &name : declaration.sets) {
        if (++work > 1048576)
          return error(
              "current supply relation validation exceeds 1048576 work units");
        if (!positiveSets.insert(setInterchangeable.findLeader(sets.at(name)))
                 .second)
          return error("non-interchangeability contradicts an existing "
                       "electrical or interchangeable declaration");
        // All source function handles have independent abstract/real roots.
        // Equality of every role is immutable evidence; equality based only on
        // today's usage mask can change on refinement and is checked finally.
        SmallVector<unsigned> fingerprint;
        for (StringRef field : upf::getSupplyFunctionNames())
          fingerprint.push_back(
              interchangeable.findLeader(id(function(name, field))));
        if (!completeFunctions.insert(std::move(fingerprint)).second)
          return error("non-interchangeability contradicts existing function "
                       "equivalence");
      }
      for (const auto &supply : declaration.supplies) {
        if (++work > 1048576)
          return error(
              "current supply relation validation exceeds 1048576 work units");
        if (!positiveRoots.insert(interchangeable.findLeader(id(supply)))
                 .second)
          return error("non-interchangeability contradicts an existing "
                       "electrical or interchangeable declaration");
      }
    }
    return TCL_OK;
  }
  bool sameSupply(const SupplyObject &a, const SupplyObject &b,
                  StringRef pendingName = {},
                  const SupplySet *pending = nullptr,
                  const SupplyBindings *pendingBindings = nullptr) const {
    if (a == b)
      return true;
    using Identity = std::pair<int, std::string>;
    auto identity = [](const SupplyObject &object) -> Identity {
      return {object.kind, object.path};
    };
    std::map<Identity, std::vector<SupplyObject>> graph;
    auto link = [&](SupplyObject x, SupplyObject y) {
      graph[identity(x)].push_back(y);
      graph[identity(y)].push_back(x);
    };
    auto add = [&](StringRef name, const SupplySet &set) {
      for (auto &[field, object] : set.functions)
        link({SupplyObject::Function, (name + "." + field).str(), set.scope},
             object);
    };
    for (auto &[name, set] : supplySets)
      add(name, pending && name == pendingName ? *pending : set);
    if (pending && !supplySets.count(pendingName.str()))
      add(pendingName, *pending);
    for (auto &[x, y] : setAssociations)
      for (StringRef field : upf::getSupplyFunctionNames())
        link(function(x, field), function(y, field));
    for (const auto &[x, y] : declaredElectricalSupplies())
      link(x, y);
    for (auto &[side, net] :
         pendingBindings ? *pendingBindings : supplyBindings)
      link({SupplyObject::Port, side.first,
            StringRef(side.first).rsplit('.').first.str()},
           net);
    std::vector<SupplyObject> work{a};
    std::set<Identity> seen;
    while (!work.empty()) {
      auto current = std::move(work.back());
      work.pop_back();
      if (current == b)
        return true;
      if (!seen.insert(identity(current)).second)
        continue;
      for (auto &next : graph[identity(current)])
        work.push_back(next);
    }
    return false;
  }
  bool hasNamedSet(StringRef name) const {
    return supplySets.count(supplySetKey(name));
  }
  bool hasNamedObject(StringRef name, bool allowSupplyPair = false) const {
    // IEEE 1801-2018 5.3.3.2/5.5: HDL declarations and UPF domains,
    // switches and supply objects share their creation scope's namespace.
    // 10.3.2.2.3 permits a supply port/net pair with the same simple name;
    // the caller still rejects a second declaration of its own class.
    // Strategies live inside a domain instead (10.6.1.1), so they are not
    // peers of objects in the surrounding HDL scope.
    std::string path = key(name);
    return hasNamedSet(name) || stateGroups.count(supplySetKey(name)) ||
           declaredHDLNames.count(path) || domains.count(path) ||
           switches.count(path) || retentionElements.count(path) ||
           (!allowSupplyPair && (nets.count(path) || supplyPorts.count(path)));
  }
  bool functionSupply(const SupplyObject &object) {
    // IEEE 1801-2018 6.24.1/6.26/6.43: a net created with -domain cannot
    // be associated with any supply-set function, including legacy primary
    // associations. Check the ORIGINAL operand before an equivalent existing
    // binding can make the update idempotent. Ports and functions keep their
    // own identities (4.3.8/6.14/10.6.1.6); electrical equivalence does not
    // transfer a distinct net declaration's ownership restriction to them.
    if (object.kind == SupplyObject::Net && domainNets.count(object.path)) {
      error("a supply net created with -domain cannot be associated with a "
            "supply-set function (IEEE 1801-2018 6.24.1): " +
            object.path);
      return false;
    }
    // 6.26.1: concrete supplies must be local; descendant references are
    // permitted through supply-net handles, not concrete net names. 6.43's
    // equivalent caller-scoped supply-set declaration obeys the same rules.
    bool descendant = StringRef(object.scope).starts_with(scope + ".");
    if (object.scope != scope && object.kind != SupplyObject::Function) {
      error("supply function requires a net or port defined in the current "
            "scope (IEEE 1801-2018 6.26)");
      return false;
    }
    if (object.scope != scope && !descendant) {
      error("function handles declared outside the current scope or its "
            "descendants are not implemented");
      return false;
    }
    return true;
  }
  void markPrimaryAssociations(std::set<std::string> sets) {
    // Whole-set associations propagate to functions connected later (6.10).
    bool changed;
    do {
      changed = false;
      for (auto &[a, b] : setAssociations)
        if (sets.count(a) || sets.count(b)) {
          changed |= sets.insert(a).second;
          changed |= sets.insert(b).second;
        }
    } while (changed);
    for (auto &[name, domain] : domains)
      if (sets.count(domain.primary))
        domain.primaryAssociated = true;
  }
  bool list(Tcl_Obj *obj, std::vector<std::string> &out) {
    Tcl_Size count;
    Tcl_Obj **items;
    if (Tcl_ListObjGetElements(interp, obj, &count, &items) != TCL_OK)
      return false;
    for (Tcl_Size i = 0; i < count; ++i)
      out.emplace_back(Tcl_GetString(items[i]));
    return true;
  }
  struct LoadParameter {
    Tcl_Obj *name, *defaultValue;
  };
  int readLoadParameters(Tcl_Obj *obj, SmallVectorImpl<LoadParameter> &out) {
    Tcl_Size count;
    Tcl_Obj **parameters;
    if (Tcl_ListObjGetElements(interp, obj, &count, &parameters) != TCL_OK)
      return TCL_ERROR;
    llvm::StringSet<> names;
    bool sawDefault = false;
    for (Tcl_Size i = 0; i < count; ++i) {
      Tcl_Size fields;
      Tcl_Obj **parts;
      if (Tcl_ListObjGetElements(interp, parameters[i], &fields, &parts) !=
          TCL_OK)
        return TCL_ERROR;
      if (fields != 1 && fields != 2)
        return error("expected {parameter_name ?default_value?} in load_upf");
      StringRef name = Tcl_GetString(parts[0]);
      if (name.empty() || name.contains("::") ||
          (name.contains('(') && name.ends_with(')')))
        return error("load_upf requires a simple scalar formal name");
      if (!names.insert(name).second)
        return error("duplicate load_upf formal parameter: " + name);
      Tcl_Obj *defaultValue = fields == 2 ? parts[1] : nullptr;
      if (sawDefault && !defaultValue)
        return error("required load_upf formal follows a defaulted formal: " +
                     name);
      sawDefault |= defaultValue != nullptr;
      Tcl_IncrRefCount(parts[0]);
      if (defaultValue)
        Tcl_IncrRefCount(defaultValue);
      out.push_back({parts[0], defaultValue});
    }
    return TCL_OK;
  }
  int evaluateLoadedFile(ArrayRef<LoadParameter> parameters) {
    if (parameters.empty())
      return Tcl_EvalFile(interp, file.c_str());
    // IEEE 1801-2018 6.33 (upf.txt:8915-8925,8939-8941): a caller
    // variable supplies the actual argument in the same Tcl namespace.
    // Only defaults created for this invocation need cleanup.
    SmallVector<LoadParameter> defaults;
    for (auto parameter : parameters) {
      if (Tcl_ObjGetVar2(interp, parameter.name, nullptr, 0))
        continue;
      if (!parameter.defaultValue)
        return error("load_upf formal requires a caller variable: " +
                     StringRef(Tcl_GetString(parameter.name)));
      defaults.push_back(parameter);
    }
    int result = TCL_OK;
    SmallVector<Tcl_Obj *> installed;
    for (auto parameter : defaults) {
      if (!Tcl_ObjSetVar2(interp, parameter.name, nullptr,
                          parameter.defaultValue, TCL_LEAVE_ERR_MSG)) {
        result = TCL_ERROR;
        Tcl_InterpState errorState = Tcl_SaveInterpState(interp, result);
        if (Tcl_ObjGetVar2(interp, parameter.name, nullptr, 0))
          installed.push_back(parameter.name);
        Tcl_RestoreInterpState(interp, errorState);
        break;
      }
      installed.push_back(parameter.name);
    }
    if (result == TCL_OK)
      result = Tcl_EvalFile(interp, file.c_str());
    if (installed.empty())
      return result;
    Tcl_InterpState state = Tcl_SaveInterpState(interp, result);
    for (auto *name : llvm::reverse(installed))
      Tcl_UnsetVar2(interp, Tcl_GetString(name), nullptr, 0);
    return Tcl_RestoreInterpState(interp, state);
  }
  LogicalResult parseAcknowledgmentDelay(StringRef spelling,
                                         IntegerAttr &ticks, FloatAttr &time) {
    Builder builder(module.getContext());
    uint64_t count;
    if (!spelling.getAsInteger(10, count)) {
      if (count > std::numeric_limits<int64_t>::max()) {
        error("acknowledgment delay exceeds the simulation time range");
        return failure();
      }
      ticks = builder.getI64IntegerAttr(count);
      return success();
    }
    // IEEE 1801-2018 6.22 (upf.txt:7533-7542): an integer uses simulation
    // ticks. A duration with units is rounded only at design precision.
    constexpr std::pair<llvm::StringLiteral, double> units[] = {
        {"fs", 1}, {"ps", 1e3}, {"ns", 1e6},
        {"us", 1e9}, {"ms", 1e12}, {"s", 1e15}};
    for (auto [unit, scale] : units) {
      StringRef number = spelling;
      if (!number.consume_back(unit))
        continue;
      double value;
      if (!number.trim().getAsDouble(value) && value >= 0 &&
          std::isfinite(value * scale)) {
        time = builder.getF64FloatAttr(value * scale);
        return success();
      }
      break;
    }
    error("expected a nonnegative acknowledgment delay with time units or in simulation ticks");
    return failure();
  }
  using Options = std::map<std::string, Tcl_Obj *>;
  using RepeatedOptions = std::map<std::string, std::vector<Tcl_Obj *>>;
  bool options(Tcl_Size objc, Tcl_Obj *const objv[], Tcl_Size first,
               std::initializer_list<StringRef> allowed, Options &out,
               RepeatedOptions *repeated = nullptr,
               std::initializer_list<StringRef> flags = {}) {
    for (Tcl_Size i = first; i < objc; ++i) {
      StringRef option = Tcl_GetString(objv[i]);
      if (!llvm::is_contained(allowed, option)) {
        error("unsupported UPF option '" + option + "' in " +
              Tcl_GetString(objv[0]));
        return false;
      }
      if (llvm::is_contained(flags, option)) {
        if (!out.emplace(option.str(), objv[i]).second) {
          error("duplicate UPF option " + option);
          return false;
        }
        continue;
      }
      if (++i == objc) {
        error("missing value for " + option);
        return false;
      }
      if (repeated)
        if (auto found = repeated->find(option.str());
            found != repeated->end()) {
          found->second.push_back(objv[i]);
          continue;
        }
      if (!out.emplace(option.str(), objv[i]).second) {
        error("duplicate UPF option " + option);
        return false;
      }
    }
    return true;
  }
  static StringRef value(const Options &options, StringRef key) {
    auto found = options.find(key.str());
    return found == options.end() ? StringRef{}
                                  : StringRef(Tcl_GetString(found->second));
  }
  Domain *domain(const Options &options, bool allowComposite = false) {
    auto found = domains.find(key(value(options, "-domain")));
    if (found == domains.end()) {
      error("unknown power domain '" + value(options, "-domain") + "'");
      return nullptr;
    }
    if (!accessScope(found->second.scope))
      return nullptr;
    if (found->second.composite && !allowComposite) {
      error("this command on a composite domain is not implemented");
      return nullptr;
    }
    return &found->second;
  }
  bool control(StringRef path, std::string &out, bool *isSigned = nullptr) {
    out = object(path);
    if (out.empty()) {
      error("design object not found: " + path);
      return false;
    }
    Operation *op = objects.at(out);
    auto type = op->getAttrOfType<TypeAttr>("semantic_type");
    Type scalar = type ? type.getValue() : Type{};
    // IEEE 1801-2018 6.22: a one-bit HDL control can also be written as a
    // packed array with singleton dimensions (for example, logic [0:0]).
    while (auto array = dyn_cast_or_null<slangir::PackedArrayType>(scalar)) {
      if (array.getLeft() != array.getRight())
        break;
      scalar = array.getElementType();
    }
    auto integral = dyn_cast_or_null<slangir::IntegralType>(scalar);
    if (!integral || integral.getWidth() != 1) {
      error("UPF control requires a one-bit integral design object: " + path);
      return false;
    }
    if (isSigned)
      *isSigned = integral.getIsSigned();
    return true;
  }
  FailureOr<ControlReference>
  reference(StringRef name,
            const std::map<std::string, ControlReference> *aliases = nullptr) {
    // Match the longest real object first: brackets can belong to an instance
    // array/generate name, rather than to the final HDL signal selection.
    size_t cut = name.size();
    while (true) {
      StringRef prefix = name.take_front(cut).rtrim();
      std::optional<ControlReference> resolved;
      if (aliases) {
        auto found = aliases->find(prefix.str());
        if (found != aliases->end())
          resolved = found->second;
      }
      auto report = [&](const llvm::Twine &message) { error(message); };
      if (!resolved) {
        std::string path = object(prefix);
        if (!path.empty()) {
          auto type =
              objects.at(path)->getAttrOfType<TypeAttr>("semantic_type");
          auto result = ControlReference::create(
              path, type ? type.getValue() : Type{},
              objects.at(path)->getAttrOfType<ArrayAttr>(
                  "declared_selection_types"),
              objects.at(path)->getAttrOfType<DenseBoolArrayAttr>(
                  "declared_selection_signedness"),
              report);
          if (failed(result))
            return failure();
          resolved = *result;
        }
      }
      if (resolved) {
        if (failed(resolved->select(name.drop_front(cut), report)))
          return failure();
        return *resolved;
      }
      if (!cut)
        break;
      cut = name.rfind('[', cut - 1);
      if (cut == StringRef::npos)
        break;
    }
    error("design object not found: " + name);
    return failure();
  }
  bool strategyBinding(StringRef handle, StringRef supplier) {
    // IEEE 1801-2018 6.10 limits a strategy's explicit -handle binding to
    // one supply set. General list-form electrical associations remain valid.
    auto found = supplySets.find(handle.str());
    if (found != supplySets.end() && !found->second.strategy.empty() &&
        !found->second.binding.empty() && found->second.binding != supplier) {
      error(
          "strategy supply handle cannot associate more than one supply set: " +
          handle);
      return false;
    }
    return true;
  }
  int applyStrategy(Domain &dom, const RetentionEdit &edit,
                    bool pendingSuppliers = false) {
    const auto &delta = edit.intent;
    if (auto macro = attributes->boundary(dom.scope, delta.top, true);
        !macro.empty())
      return error("retention strategy creation/refinement crosses macro "
                   "terminal boundary: " +
                   dom.scope);
    if (!referenceFrames.empty())
      referenceFrames.back().references.push_back(
          {dom.scope, delta.scope, delta.top,
           delta.location.value_or(module.getLoc()), true});
    auto found = dom.retentions.find(delta.name);
    if (found != dom.retentions.end() && !edit.update)
      return error("retention strategy already exists; use -update");
    if (found == dom.retentions.end() && edit.update)
      return error("cannot update an unknown retention strategy");
    if (edit.update && found->second.sourceOrdinal >= delta.sourceOrdinal)
      return error(
          "cannot update a retention strategy before its base declaration");
    Retention next;
    if (found != dom.retentions.end()) {
      next = found->second;
      if (next.scope != delta.scope)
        return error("retention update must execute in the original scope");
    } else {
      if (dom.retentions.size() >= 256)
        return error("power domain exceeds 256 retention strategies");
      next.name = delta.name;
      next.scope = delta.scope;
      next.top = delta.top;
      next.location = delta.location;
      next.sourceOrdinal = delta.sourceOrdinal;
      std::string stem =
          StringRef(dom.primary).drop_back(8).str() + "." + delta.name;
      if (supplySets.count(stem) || dom.isolations.count(delta.name) ||
          dom.repeaters.count(delta.name))
        return error("retention strategy name conflicts with another object in "
                     "the domain");
      next.retentionSupply = stem + ".retention_supply";
      next.primarySupply = stem + ".primary_supply";
      if (supplySets.count(next.retentionSupply) ||
          supplySets.count(next.primarySupply))
        return error("retention strategy supply handle already exists");
    }
    next.elements.insert(delta.elements.begin(), delta.elements.end());
    next.excluded.insert(delta.excluded.begin(), delta.excluded.end());
    if (next.elements.size() > 4096 || next.excluded.size() > 4096)
      return error("retention selection exceeds 4096 elements");
    next.hasElements |= delta.hasElements;
    next.noRetention |= delta.noRetention;
    next.useRetentionAsPrimary |= delta.useRetentionAsPrimary;
    auto refine = [&](auto &target, auto proposed, StringRef description) {
      if (target && proposed && target != proposed) {
        error("conflicting or unsupported retention " + description +
              " refinement");
        return false;
      }
      if (proposed)
        target = proposed;
      return true;
    };
    if (!refine(next.save, delta.save, "trigger") ||
        !refine(next.restore, delta.restore, "trigger") ||
        !refine(next.saveCondition, delta.saveCondition, "condition") ||
        !refine(next.restoreCondition, delta.restoreCondition, "condition") ||
        !refine(next.condition, delta.condition, "condition") ||
        !refine(next.retentionSupplyCorrupt, delta.retentionSupplyCorrupt,
                "corruption parameter") ||
        !refine(next.saveRestoreCorrupt, delta.saveRestoreCorrupt,
                "corruption parameter"))
      return TCL_ERROR;
    size_t tokens = 0;
    auto count = [&](const Retention &retention) {
      for (auto expression : {retention.saveCondition,
                              retention.restoreCondition, retention.condition})
        if (expression)
          tokens += expression.getTokens().size();
    };
    for (auto &[name, retention] : dom.retentions)
      if (name != delta.name)
        count(retention);
    count(next);
    if (tokens > 65536)
      return error("power domain exceeds 65536 retention expression tokens");
    std::map<std::string, SupplySet> handles;
    SmallVector<std::pair<std::string, std::string>> links;
    if (found == dom.retentions.end()) {
      for (auto &id : {next.retentionSupply, next.primarySupply}) {
        SupplySet handle;
        // 10.6.1.2: strategy identity is in the physical domain's HDL scope;
        // 5.10/8.3.2: updates still use the command's original execution scope.
        handle.scope = dom.scope;
        handle.updateScope = delta.scope;
        handle.handle = true;
        handle.location = delta.location;
        handle.owner = dom.name;
        handle.strategy = delta.name;
        handle.required = {"power", "ground"};
        handles.emplace(id, std::move(handle));
      }
      handles.at(next.primarySupply).binding = dom.primary;
      links.emplace_back(next.primarySupply, dom.primary);
    }
    if (!edit.supplier.empty()) {
      if (edit.supplier == next.retentionSupply)
        return error(
            "retention supply cannot refer to its own predefined handle");
      if (!pendingSuppliers && !supplySets.count(edit.supplier) &&
          !handles.count(edit.supplier))
        return error("unknown retention supply set: " + edit.supplier);
      if (!strategyBinding(next.retentionSupply, edit.supplier))
        return TCL_ERROR;
      links.emplace_back(next.retentionSupply, edit.supplier);
    }
    // A failed leaf leaves its own declaration intact. Composite callers wrap
    // all leaves and the provenance record in a single compiler transaction.
    supplySets.insert(handles.begin(), handles.end());
    if (!edit.supplier.empty()) {
      auto &handle = supplySets.at(next.retentionSupply);
      handle.binding = edit.supplier;
      handle.explicitStrategySupply = true;
    }
    setAssociations.insert(setAssociations.end(), links.begin(), links.end());
    dom.retentions.insert_or_assign(delta.name, std::move(next));
    return TCL_OK;
  }
  int applyStrategy(Domain &dom, const IsolationEdit &edit,
                    bool pendingSuppliers = false) {
    // Placement depends on final normalized extents, including exclusions and
    // later domain updates. Preserve source authority for the shared preflight;
    // journaling raw selectors here would invent effects in empty extents.
    std::string path =
        StringRef(dom.primary).drop_back(8).str() + "." + edit.name;
    if (dom.retentions.count(edit.name) || dom.repeaters.count(edit.name) ||
        supplySets.count(path))
      return error("isolation strategy name conflicts with another object in "
                   "the domain");
    auto prior = dom.isolations.find(edit.name);
    if (prior == dom.isolations.end()) {
      if (edit.update)
        return error("isolation -update requires a base strategy: " + edit.name);
      dom.isolations.try_emplace(edit.name, edit);
      return TCL_OK;
    }
    if (!edit.update)
      return error("isolation strategy already exists: " + edit.name);
    // IEEE 1801-2018 6.45 (upf.txt:10033-10045): accumulate selections
    // independently of the base strategy's control and clamp.
    if (edit.elements) {
      if (!prior->second.elements)
        prior->second.elements.emplace();
      llvm::append_range(*prior->second.elements, *edit.elements);
    }
    llvm::append_range(prior->second.excluded, edit.excluded);
    return TCL_OK;
  }
  int applyStrategy(Domain &dom, const RepeaterEdit &edit,
                    bool pendingSuppliers = false) {
    std::string path =
        StringRef(dom.primary).drop_back(8).str() + "." + edit.name;
    if (dom.retentions.count(edit.name) || dom.isolations.count(edit.name) ||
        supplySets.count(path))
      return error("repeater strategy name conflicts with another object in "
                   "the domain");
    auto prior = dom.repeaters.find(edit.name);
    if (prior == dom.repeaters.end()) {
      if (edit.update)
        return error("repeater -update requires a base strategy: " + edit.name);
      dom.repeaters.try_emplace(edit.name, edit);
      return TCL_OK;
    }
    if (!edit.update)
      return error("repeater strategy already exists: " + edit.name);
    if (edit.elements) {
      if (!prior->second.elements)
        prior->second.elements.emplace();
      llvm::append_range(*prior->second.elements, *edit.elements);
    }
    llvm::append_range(prior->second.excluded, edit.excluded);
    return TCL_OK;
  }
  int applyStrategy(Domain &dom, const StrategyEdit &edit,
                    bool pendingSuppliers = false) {
    return std::visit(
        [&](const auto &delta) {
          return applyStrategy(dom, delta, pendingSuppliers);
        },
        edit);
  }
  int validateStrategySupplier(const StrategyEdit &edit) {
    if (auto retention = std::get_if<RetentionEdit>(&edit);
        retention && !retention->supplier.empty() &&
        !supplySets.count(retention->supplier))
      return error("unknown retention supply set: " + retention->supplier);
    return TCL_OK;
  }
  std::set<std::string> physicalLeaves(StringRef name) const {
    std::set<std::string> leaves, seen;
    std::vector<std::string> work{name.str()};
    while (!work.empty()) {
      std::string current = std::move(work.back());
      work.pop_back();
      if (!seen.insert(current).second)
        continue;
      const auto &dom = domains.at(current);
      if (!dom.composite)
        leaves.insert(current);
      else
        work.insert(work.end(), dom.subdomains.begin(), dom.subdomains.end());
    }
    return leaves;
  }
  int strategyTransaction(llvm::function_ref<int()> action) {
    auto oldDomains = domains;
    auto oldSets = supplySets;
    auto oldLinks = setAssociations;
    size_t oldCount = compositeStrategies.size();
    size_t oldCost = compositeStrategyCost;
    int result = action();
    if (result != TCL_OK) {
      domains = std::move(oldDomains);
      supplySets = std::move(oldSets);
      setAssociations = std::move(oldLinks);
      compositeStrategies.resize(oldCount);
      compositeStrategyCost = oldCost;
    }
    return result;
  }
  int distributeStrategy(const std::string &target, StrategyEdit edit) {
    if (!domains.at(target).composite) {
      int result = applyStrategy(domains.at(target), edit);
      if (result == TCL_OK)
        Tcl_ResetResult(interp);
      return result;
    }
    // Empty containers still retain deltas for future members. Bound that
    // compiler inventory independently of per-leaf strategy/expression limits.
    size_t cost = 1;
    if (auto retention = std::get_if<RetentionEdit>(&edit)) {
      cost +=
          retention->intent.elements.size() + retention->intent.excluded.size();
      for (auto expression :
           {retention->intent.condition, retention->intent.saveCondition,
            retention->intent.restoreCondition})
        if (expression)
          cost += expression.getTokens().size();
    } else if (auto isolation = std::get_if<IsolationEdit>(&edit)) {
      cost += isolation->excluded.size();
      if (isolation->elements)
        cost += isolation->elements->size();
    } else if (auto repeater = std::get_if<RepeaterEdit>(&edit)) {
      cost += repeater->excluded.size();
      if (repeater->elements)
        cost += repeater->elements->size();
    }
    if (cost > 1048576 - compositeStrategyCost)
      return error("composite strategy provenance exceeds 1048576 work units");
    return strategyTransaction([&] {
      CompositeStrategyEdit record{target, std::move(edit), {}};
      for (const auto &leaf : physicalLeaves(target)) {
        if (applyStrategy(domains.at(leaf), record.edit, true) != TCL_OK)
          return TCL_ERROR;
        record.applied.insert(leaf);
      }
      if (validateStrategySupplier(record.edit) != TCL_OK)
        return TCL_ERROR;
      compositeStrategies.push_back(std::move(record));
      compositeStrategyCost += cost;
      Tcl_ResetResult(interp);
      return TCL_OK;
    });
  }
  int propagateStrategies() {
    // 5.10/8.3.3: membership updates change which leaves receive prior typed
    // contributions. Reapply only missing contributions, in source order;
    // existing leaf refinements and handle catalogs are never replaced.
    SmallVector<std::pair<size_t, std::string>> applied;
    for (auto [index, record] : llvm::enumerate(compositeStrategies))
      for (const auto &leaf : physicalLeaves(record.domain))
        if (!record.applied.count(leaf)) {
          if (applyStrategy(domains.at(leaf), record.edit) != TCL_OK) {
            for (auto &[previous, path] : applied)
              compositeStrategies[previous].applied.erase(path);
            return TCL_ERROR;
          }
          record.applied.insert(leaf);
          applied.emplace_back(index, leaf);
        }
    return TCL_OK;
  }
  std::string retentionListKey(StringRef name) const {
    size_t slash = name.rfind('/');
    if (slash == StringRef::npos)
      return key(name);
    std::string owner = queries.resolve(
        slash == 0 ? StringRef("/") : name.take_front(slash), scope, top);
    return owner.empty() ? std::string{}
                         : owner + "." + name.drop_front(slash + 1).str();
  }
  bool retentionSelectors(Tcl_Obj *value,
                          std::map<std::string, Attribute> &target,
                          bool allowLists = false) {
    std::vector<std::string> names;
    if (!list(value, names))
      return false;
    for (auto &name : names) {
      std::string listName = retentionListKey(name);
      if (allowLists && retentionElements.count(listName)) {
        if (!accessScope(retentionElements.at(listName).scope))
          return false;
        target.emplace(listName,
                       FlatSymbolRefAttr::get(module.getContext(), listName));
        continue;
      }
      std::string path = object(name);
      if (path.empty()) {
        if (queries.isNamedBlock(queries.resolve(name, scope, top)))
          error("not a supported whole-process retention selector: " + name);
        else
          error("unknown or unsupported retention selector (whole signals, "
                "instances and supported whole processes are accepted): " +
                name);
        return false;
      }
      bool instance = queries.isScope(path);
      bool process = queries.process(path) != nullptr;
      target.emplace(path, upf::RetentionElementAttr::get(
                               module.getContext(),
                               StringAttr::get(module.getContext(), path),
                               instance  ? upf::RetentionElementKind::Instance
                               : process ? upf::RetentionElementKind::Process
                                         : upf::RetentionElementKind::Signal));
    }
    if (target.size() > 4096) {
      error("retention selection exceeds 4096 elements");
      return false;
    }
    return true;
  }
  int assertionControl(Tcl_Size objc, Tcl_Obj *const objv[]) {
    if (top.empty())
      return error("UPF requires a unique elaborated design top");
    // IEEE 1801-2018 6.55 (upf.txt:12146–12175,12236–12237) allows
    // an optional Boolean value for -transitive and one activation source.
    Options opts;
    bool transitive = true;
    for (Tcl_Size index = 1; index < objc; ++index) {
      StringRef option = Tcl_GetString(objv[index]);
      if (option == "-transitive") {
        if (!opts.emplace(option.str(), objv[index]).second)
          return error("duplicate UPF option " + option);
        if (index + 1 < objc &&
            !StringRef(Tcl_GetString(objv[index + 1])).starts_with('-')) {
          int flag;
          if (Tcl_GetBooleanFromObj(interp, objv[++index], &flag) != TCL_OK)
            return TCL_ERROR;
          transitive = flag;
        }
        continue;
      }
      if (!llvm::is_contained(
              ArrayRef<StringRef>{"-elements", "-exclude_elements", "-domain",
                                  "-model", "-controlling_domain",
                                  "-control_expr", "-type"},
              option))
        return error("unsupported sim_assertion_control option: " + option);
      if (++index == objc)
        return error("missing value for " + option);
      if (!opts.emplace(option.str(), objv[index]).second)
        return error("duplicate UPF option " + option);
    }
    if (opts.count("-controlling_domain") && opts.count("-control_expr"))
      return error("specify either -controlling_domain or -control_expr");
    StringRef kind = opts.count("-type") ? value(opts, "-type") : "reset";
    if (kind != "reset" && kind != "suspend" && kind != "kill")
      return error("assertion control type must be reset, suspend, or kill");

    SmallVector<std::string> scopes;
    if (opts.count("-model")) {
      // IEEE 1801-2018 5.8 (upf.txt:4514–4523) applies model-relative
      // rules across occurrences. Searches from outside the model stop at
      // leaf cells, including instances without descendants (upf.txt:1024).
      StringRef name = value(opts, "-model");
      bool atModelTop = model(scope) == name;
      llvm::StringSet<> parents;
      if (!atModelTop)
        for (const auto &[path, object] : objects)
          if (isa<slangir::InstanceSymbolOp>(object))
            if (auto owner =
                    object->getParentOfType<slangir::InstanceSymbolOp>())
              if (auto ownerPath = owner.getHierarchicalName())
                parents.insert(*ownerPath);
      bool knownModel = false;
      for (const auto &[path, object] : objects) {
        if (!isa<slangir::InstanceSymbolOp>(object) || model(path) != name)
          continue;
        knownModel = true;
        if (atModelTop ? !attributes->boundary(path, top, false, true).empty()
                       : (!upf::isWithinPath(path, top) ||
                          !parents.contains(path) ||
                          attributes->insideLeaf(path, top, true)))
          continue;
        scopes.push_back(path);
      }
      if (!knownModel)
        return error("unknown assertion control model: " + name);
    } else {
      scopes.push_back(scope);
    }

    auto location = declarationLocation();
    std::string previousScope = scope, previousTop = top;
    auto restore = llvm::scope_exit([&] {
      scope = previousScope;
      top = previousTop;
    });
    OpBuilder builder(module.getBodyRegion());
    builder.setInsertionPointToEnd(module.getBody());
    for (const auto &targetScope : scopes) {
      scope = targetScope;
      if (opts.count("-model"))
        top = scope;
      auto selectors = [&](StringRef option) -> FailureOr<ArrayAttr> {
        auto found = opts.find(option.str());
        if (found == opts.end())
          return ArrayAttr{};
        std::vector<std::string> names;
        if (!list(found->second, names))
          return failure();
        SmallVector<Attribute> paths;
        for (const auto &name : names) {
          std::string path = queries.resolve(name, scope, top);
          if (path.empty())
            path = resolve(name);
          if (!accessScope(path))
            return failure();
          paths.push_back(builder.getStringAttr(path));
        }
        return builder.getArrayAttr(paths);
      };
      auto selected = selectors("-elements");
      auto excluded = selectors("-exclude_elements");
      if (failed(selected) || failed(excluded))
        return TCL_ERROR;
      auto domainRef =
          [&](StringRef option) -> FailureOr<FlatSymbolRefAttr> {
        if (!opts.count(option.str()))
          return FlatSymbolRefAttr{};
        auto found = domains.find(key(value(opts, option)));
        if (found == domains.end() || found->second.composite ||
            !accessScope(found->second.scope)) {
          error("unknown assertion control power domain: " +
                value(opts, option));
          return failure();
        }
        return FlatSymbolRefAttr::get(module.getContext(), found->first);
      };
      auto domain = domainRef("-domain");
      auto controlling = domainRef("-controlling_domain");
      if (failed(domain) || failed(controlling))
        return TCL_ERROR;

      upf::ExpressionAttr condition;
      if (opts.count("-control_expr")) {
        auto parsed = parseUPFBooleanExpression(
            value(opts, "-control_expr"), module.getContext(),
            [&](StringRef path) -> FailureOr<upf::ExpressionTokenAttr> {
              auto ref = reference(path);
              if (failed(ref))
                return failure();
              return ref->token(module.getContext());
            },
            [&](const Twine &message) { error(message); });
        if (failed(parsed))
          return TCL_ERROR;
        condition = *parsed;
      }
      upf::UPFAssertionControlOp::create(
          builder, location, builder.getStringAttr(scope), *selected,
          *excluded ? *excluded : builder.getArrayAttr({}), *domain,
          *controlling, condition, builder.getStringAttr(kind),
          builder.getBoolAttr(transitive), ArrayAttr{});
    }
    Tcl_ResetResult(interp);
    return TCL_OK;
  }
  int setRetentionElements(Tcl_Size objc, Tcl_Obj *const objv[]) {
    StringRef name = Tcl_GetString(objv[1]);
    if (!identifier(name) || !creationScope(scope))
      return TCL_ERROR;
    if (hasNamedObject(name))
      return error("retention list name conflicts with an existing object");
    if (retentionElements.size() >= 4096)
      return error("design exceeds 4096 retention lists");
    RetentionElements next;
    next.scope = scope;
    next.location = declarationLocation();
    Options opts;
    std::set<std::string> seen;
    for (Tcl_Size i = 2; i < objc; ++i) {
      StringRef option = Tcl_GetString(objv[i]);
      if (!seen.insert(option.str()).second)
        return error("duplicate UPF option " + option);
      if (option == "-transitive") {
        if (i + 1 < objc &&
            !StringRef(Tcl_GetString(objv[i + 1])).starts_with('-')) {
          int flag;
          if (Tcl_GetBooleanFromObj(interp, objv[++i], &flag) != TCL_OK)
            return TCL_ERROR;
          next.transitive = flag;
        }
        continue;
      }
      if (option != "-elements" && option != "-exclude_elements" &&
          option != "-applies_to" && option != "-retention_purpose")
        return error("unsupported set_retention_elements option: " + option);
      if (++i == objc)
        return error("missing value for " + option);
      opts.emplace(option.str(), objv[i]);
    }
    if (!opts.count("-elements"))
      return error("set_retention_elements requires -elements");
    if (!retentionSelectors(opts.at("-elements"), next.elements) ||
        (opts.count("-exclude_elements") &&
         !retentionSelectors(opts.at("-exclude_elements"), next.excluded)))
      return TCL_ERROR;
    if (auto it = opts.find("-applies_to"); it != opts.end()) {
      next.appliesTo = upf::symbolizeRetentionFilter(Tcl_GetString(it->second));
      if (!next.appliesTo)
        return error("retention filter must be required, optional, "
                     "not_required, or not_optional");
    }
    if (auto it = opts.find("-retention_purpose"); it != opts.end()) {
      auto purpose = upf::symbolizeRetentionPurpose(Tcl_GetString(it->second));
      if (!purpose)
        return error("retention purpose must be required or optional");
      next.purpose = *purpose;
    }
    retentionElements.emplace(key(name), std::move(next));
    Tcl_ResetResult(interp);
    return TCL_OK;
  }
  int setRetention(Tcl_Size objc, Tcl_Obj *const objv[]) {
    // IEEE 1801-2018 6.50/8.3.2: merge explicit updates before applying any
    // defaults. Keep selectors and their provenance until register inference.
    Options opts;
    std::set<std::string> flags;
    for (Tcl_Size i = 2; i < objc; ++i) {
      StringRef option = Tcl_GetString(objv[i]);
      if (option == "-update" || option == "-no_retention" ||
          option == "-use_retention_as_primary") {
        if (!flags.insert(option.str()).second)
          return error("duplicate UPF option " + option);
        continue;
      }
      if (!llvm::is_contained(
              ArrayRef<StringRef>{"-domain", "-elements", "-exclude_elements",
                                  "-retention_supply", "-save_signal",
                                  "-restore_signal", "-save_condition",
                                  "-restore_condition", "-retention_condition",
                                  "-parameters"},
              option))
        return error("unsupported set_retention option: " + option);
      if (++i == objc)
        return error("missing value for " + option);
      if (!opts.emplace(option.str(), objv[i]).second)
        return error("duplicate UPF option " + option);
    }
    Domain *dom = domain(opts, true);
    if (!dom)
      return TCL_ERROR;
    std::string target = dom->name;
    StringRef name = Tcl_GetString(objv[1]);
    if (!identifier(name))
      return TCL_ERROR;
    Retention next;
    next.name = name.str();
    next.scope = scope;
    next.top = top;
    next.location = declarationLocation();
    next.sourceOrdinal = ++strategyOrdinal;
    auto selectors = [&](StringRef option, auto &target) {
      auto it = opts.find(option.str());
      if (it == opts.end())
        return true;
      return retentionSelectors(it->second, target, option == "-elements");
    };
    if (!selectors("-elements", next.elements) ||
        !selectors("-exclude_elements", next.excluded))
      return TCL_ERROR;
    next.hasElements |= opts.count("-elements");
    next.noRetention |= flags.count("-no_retention");
    // IEEE 1801-2018 6.50/8.3.2: add the output-driver choice to the staged
    // strategy, preserving it across updates and rolling back caught errors.
    next.useRetentionAsPrimary |= flags.count("-use_retention_as_primary");
    auto trigger = [&](StringRef option, upf::RetentionTriggerAttr &target) {
      auto it = opts.find(option.str());
      if (it == opts.end())
        return true;
      std::vector<std::string> fields;
      if (!list(it->second, fields))
        return false;
      if (fields.size() != 2) {
        error("retention signal requires {logic_net high|low|posedge|negedge}");
        return false;
      }
      auto kind = upf::symbolizeRetentionTriggerKind(fields[1]);
      if (!kind) {
        error("retention signal sense must be high, low, posedge, or negedge");
        return false;
      }
      auto ref = reference(fields[0]);
      if (failed(ref))
        return false;
      if (ref->width != 1) {
        error("retention signal requires a scalar HDL reference");
        return false;
      }
      auto proposed = upf::RetentionTriggerAttr::get(
          module.getContext(), ref->token(module.getContext()), *kind);
      if (target && target != proposed) {
        error("conflicting or unsupported retention trigger refinement");
        return false;
      }
      target = proposed;
      return true;
    };
    auto condition = [&](StringRef option, upf::ExpressionAttr &target) {
      auto it = opts.find(option.str());
      if (it == opts.end())
        return true;
      // 6.50/5.4: names use the current command scope. Switch control aliases
      // and the special all-references-known rule of 6.22 do not apply.
      auto parsed = parseUPFBooleanExpression(
          Tcl_GetString(it->second), module.getContext(),
          [&](StringRef path) -> FailureOr<upf::ExpressionTokenAttr> {
            auto ref = reference(path);
            if (failed(ref))
              return failure();
            return ref->token(module.getContext());
          },
          [&](const llvm::Twine &message) { error(message); });
      if (failed(parsed))
        return false;
      if (target && target != *parsed) {
        error("conflicting or unsupported retention condition refinement");
        return false;
      }
      target = *parsed;
      return true;
    };
    if (!trigger("-save_signal", next.save) ||
        !trigger("-restore_signal", next.restore) ||
        !condition("-save_condition", next.saveCondition) ||
        !condition("-restore_condition", next.restoreCondition) ||
        !condition("-retention_condition", next.condition))
      return TCL_ERROR;
    if (auto it = opts.find("-parameters"); it != opts.end()) {
      std::vector<std::string> values;
      if (!list(it->second, values))
        return TCL_ERROR;
      std::set<std::string> parameters(values.begin(), values.end());
      for (StringRef flag : {"RET_SUP_COR", "SAV_RES_COR"})
        if (parameters.count(flag.str()) &&
            parameters.count(("NO_" + flag).str()))
          return error("conflicting retention corruption parameters");
      for (auto &value : values)
        if (value != "RET_SUP_COR" && value != "NO_RET_SUP_COR" &&
            value != "SAV_RES_COR" && value != "NO_SAV_RES_COR")
          return error("unsupported retention corruption parameter: " + value);
      if (parameters.count("RET_SUP_COR") || parameters.count("NO_RET_SUP_COR"))
        next.retentionSupplyCorrupt = parameters.count("RET_SUP_COR") != 0;
      if (parameters.count("SAV_RES_COR") || parameters.count("NO_SAV_RES_COR"))
        next.saveRestoreCorrupt = parameters.count("SAV_RES_COR") != 0;
    }
    RetentionEdit edit;
    edit.intent = std::move(next);
    edit.update = flags.count("-update");
    if (opts.count("-retention_supply")) {
      edit.supplier = supplySetKey(value(opts, "-retention_supply"));
      if (edit.supplier.empty())
        return TCL_ERROR;
    }
    return distributeStrategy(target, std::move(edit));
  }
  int parseTransition(Tcl_Obj *row, TransitionCatalog &catalog) {
    Tcl_Size count;
    Tcl_Obj **fields;
    if (Tcl_ListObjGetElements(interp, row, &count, &fields) != TCL_OK)
      return TCL_ERROR;
    if (!count)
      return error("a power state transition requires a name");
    StringRef name = Tcl_GetString(fields[0]);
    if (!identifier(name))
      return TCL_ERROR;
    StateTransition transition;
    bool hasLegality = false;
    std::set<std::string> options;
    for (Tcl_Size i = 1; i < count; ++i) {
      StringRef option = Tcl_GetString(fields[i]);
      if (!options.insert(option.str()).second)
        return error("duplicate state-transition option: " + option);
      if (option == "-legal" || option == "-illegal") {
        if (hasLegality)
          return error("a transition must have only one legality");
        hasLegality = true;
        transition.illegal = option == "-illegal";
        continue;
      }
      if (++i == count)
        return error("missing value for " + option);
      if (option == "-from" || option == "-to") {
        auto &endpoints =
            option == "-from" ? transition.from : transition.to;
        if (!list(fields[i], endpoints.emplace()))
          return TCL_ERROR;
      } else if (option == "-paired") {
        Tcl_Size size;
        Tcl_Obj **pairs;
        if (Tcl_ListObjGetElements(interp, fields[i], &size, &pairs) !=
            TCL_OK)
          return TCL_ERROR;
        for (Tcl_Size pair = 0; pair < size; ++pair) {
          std::vector<std::string> endpoints;
          if (!list(pairs[pair], endpoints))
            return TCL_ERROR;
          if (endpoints.size() != 2 || endpoints[0] == endpoints[1])
            return error("a paired transition requires two distinct power states");
          transition.paired.emplace_back(std::move(endpoints[0]),
                                         std::move(endpoints[1]));
        }
      } else
        return error("unsupported state-transition option: " + option);
    }
    // IEEE 1801-2018 6.7 (upf.txt:5573-5578,5610-5611): a row
    // has both endpoint lists, one or more explicit pairs, or both forms.
    if (transition.from.has_value() != transition.to.has_value() ||
        (!transition.from && transition.paired.empty()))
      return error(
          "a transition requires -from and -to or a nonempty -paired list");
    if (transition.from) {
      llvm::StringSet<> from;
      for (auto &source : *transition.from)
        from.insert(source);
      if (llvm::any_of(*transition.to, [&](StringRef state) {
            return from.contains(state);
          }))
        return error(
            "a transition cannot explicitly name the same from and to state");
    }
    if (!catalog.transitions.try_emplace(name.str(), std::move(transition)).second)
      return error("duplicate state transition: " + name);
    return TCL_OK;
  }
  // IEEE 1801-2018 6.5.6(e-g) (upf.txt:5365-5371): group predicates may
  // read other objects' active states and HDL signals. Groups have no simstate.
  FailureOr<upf::StateLogicAttr> parseGroupCondition(StringRef expression,
                                                     const StateGroup &group,
                                                     StringRef object) {
    auto control = [&](StringRef name) -> FailureOr<upf::ExpressionTokenAttr> {
      auto signal = reference(name);
      if (failed(signal))
        return failure();
      return signal->token(module.getContext());
    };
    auto powerObject = [&](StringRef name) -> FailureOr<FlatSymbolRefAttr> {
      std::string id = supplySetKey(name);
      // IEEE 1801-2018 6.5.2 (upf.txt:5186-5188) permits supply-set handle
      // names relative to the domain whose state is being defined.
      if (!group.domain.empty() && !name.contains('/') && !name.contains('.')) {
        StringRef prefix = domains.at(group.domain).primary;
        if (prefix.consume_back("primary")) {
          auto handle = (prefix + name).str();
          if (supplySets.count(handle))
            id = std::move(handle);
        }
      }
      if (id.empty())
        return failure();
      StringRef referencedScope;
      if (id == object) {
        referencedScope = group.scope;
      } else if (auto other = stateGroups.find(id);
                 other != stateGroups.end()) {
        referencedScope = other->second.scope;
        if (!accessScope(referencedScope))
          return failure();
      } else if (auto set = supplySets.find(id); set != supplySets.end()) {
        referencedScope = set->second.scope;
      } else {
        if (domains.count(key(name))) {
          error("power domain has no declared power-state catalog: " + name);
          return failure();
        }
        return FlatSymbolRefAttr{};
      }
      // IEEE 1801-2018 6.21 (upf.txt:7265-7268): referenced states belong
      // to objects in this group's scope or its descendant subtree.
      if (!upf::isWithinPath(referencedScope, group.scope)) {
        error("power-state group reference is outside its scope: " + name);
        return failure();
      }
      return FlatSymbolRefAttr::get(module.getContext(), id);
    };
    return parseUPFStateLogic(
        expression, module.getContext(), control, powerObject,
        [&](const llvm::Twine &message) { error(message); });
  }

  // A hierarchical name contributes an implicit equality with its parent
  // (IEEE 1801-2018 6.5.1, upf.txt:5086-5098).
  FailureOr<StringAttr> hierarchicalParent(StringRef name) {
    if (!name.contains('.')) {
      if (!identifier(name))
        return failure();
      return StringAttr{};
    }
    auto [parent, simple] = name.rsplit('.');
    if (!identifier(simple))
      return failure();
    if (parent.empty()) {
      error("hierarchical power state requires an abstract state name");
      return failure();
    }
    return StringAttr::get(module.getContext(), parent);
  }

  // A single positive equality with another state of the same object in
  // a definite conjunction establishes a refinement (upf.txt:2684-2702,
  // 2716-2729). Store it as the typed parent and remove the duplicated term
  // from the condition. Other group state references remain ordinary reads.
  FailureOr<std::pair<upf::StateLogicAttr, StringAttr>>
  extractRefinement(upf::StateLogicAttr expression, StringRef object,
                    StringAttr hierarchy) {
    using Opcode = upf::ExpressionOpcode;
    upf_detail::Expression tree(expression);
    unsigned selfReferences = 0;
    for (auto attr : expression.getTokens())
      if (auto ref = dyn_cast<upf::StateReferenceAttr>(attr))
        selfReferences += ref.getObject().getValue() == object;

    upf::StateReferenceAttr refinement;
    bool definite = true;
    SmallVector<unsigned> nodes{unsigned(tree.nodes.size() - 1)};
    while (!nodes.empty()) {
      const auto &node = tree.nodes[nodes.pop_back_val()];
      if (node.state) {
        if (node.state.getObject().getValue() == object)
          refinement = node.state;
        continue;
      }
      auto opcode = node.token.getOpcode();
      if (opcode == Opcode::And || opcode == Opcode::BitAnd) {
        nodes.push_back(node.left);
        nodes.push_back(node.right);
      } else if (opcode == Opcode::Or || opcode == Opcode::BitOr ||
                 opcode == Opcode::BitXor) {
        definite = false;
      }
    }
    if (hierarchy && (!definite || selfReferences != 0)) {
      error("hierarchical power state requires a definite defining expression");
      return failure();
    }
    if (!definite || selfReferences != 1 || !refinement)
      return std::pair{expression, hierarchy};

    StringAttr parent = refinement.getState();
    if (parent.getValue() == "ERROR" || parent.getValue() == "UNDEFINED")
      return std::pair{expression, hierarchy};
    auto *context = module.getContext();
    auto type = IntegerType::get(context, 1);
    auto one = upf::ExpressionTokenAttr::get(
        context, Opcode::Constant, {}, IntegerAttr::get(type, 1),
        IntegerAttr::get(type, 0), false, false, 1, 1, 0);
    SmallVector<Attribute> tokens(expression.getTokens().begin(),
                                  expression.getTokens().end());
    std::replace(tokens.begin(), tokens.end(), Attribute(refinement),
                 Attribute(one));
    return std::pair{
        upf::StateLogicAttr::get(context, ArrayAttr::get(context, tokens)),
        parent};
  }

  int addGroupState(StringRef object, StateGroup &group, Tcl_Obj *row) {
    std::vector<std::string> fields;
    if (!list(row, fields))
      return TCL_ERROR;
    if (fields.empty())
      return error("group power state requires a name");
    StringRef name = fields.front();
    auto hierarchy = hierarchicalParent(name);
    if (failed(hierarchy))
      return TCL_ERROR;
    if (name == "ERROR" || name == "UNDEFINED")
      return error("cannot edit a predefined group power state: " + name);
    auto found = group.states.find(name.str());
    auto prior =
        found == group.states.end() ? upf::GroupStateAttr{} : found->second;
    auto condition = prior ? prior.getCondition() : upf::StateLogicAttr{};
    StringAttr parent = prior ? prior.getAbstractState() : *hierarchy;
    bool illegal = prior && prior.getIllegal();
    llvm::StringSet<> options;
    for (size_t i = 1; i < fields.size(); ++i) {
      StringRef option = fields[i];
      if (!options.insert(option).second)
        return error("duplicate power-state option: " + option);
      if (option == "-logic_expr") {
        if (++i == fields.size())
          return error("missing value for -logic_expr");
        auto parsed = parseGroupCondition(fields[i], group, object);
        if (failed(parsed))
          return TCL_ERROR;
        auto definition = extractRefinement(*parsed, object, *hierarchy);
        if (failed(definition))
          return TCL_ERROR;
        auto [nextCondition, nextParent] = *definition;
        if ((condition && condition != nextCondition) ||
            (prior && parent != nextParent))
          return error(
              "conflicting or unsupported logic-expression refinement");
        condition = nextCondition;
        parent = nextParent;
      } else if (option == "-illegal" || option == "-legal") {
        if (options.contains("-legal") && options.contains("-illegal"))
          return error("group power state cannot be both -legal and -illegal");
        if (option == "-legal" && illegal)
          return error("illegal power state cannot be made legal");
        illegal = option == "-illegal";
      } else if (option == "-supply_expr" || option == "-simstate") {
        return error(llvm::Twine(group.domain.empty() ? "group" : "domain") +
                     " power states do not support " + option +
                     " (IEEE 1801-2018 6.5.6)");
      } else {
        return error("unsupported power-state option: " + option);
      }
    }
    if (parent && !group.states.count(parent.str()))
      return error("unknown abstract power state " + parent.getValue());
    if (group.complete && !prior && !parent)
      return error("cannot add a fundamental power state after -complete");
    auto nameAttr = StringAttr::get(module.getContext(), name);
    group.states.insert_or_assign(
        name.str(), upf::GroupStateAttr::get(module.getContext(), nameAttr,
                                             condition, illegal, parent));
    return TCL_OK;
  }

  int addGroupStates(StringRef object, StateGroup &group,
                     ArrayRef<Tcl_Obj *> rows, bool update, bool complete) {
    if (!accessScope(group.scope, true))
      return TCL_ERROR;
    if (group.stateScope && *group.stateScope != scope)
      return error("power-state updates must use the original execution scope");
    if (group.stateScope.has_value() != update)
      return error(
          update ? "a first command defining new power states must omit -update"
                 : "subsequent add_power_state commands require -update");
    StateGroup pending = group;
    for (auto row : rows)
      if (addGroupState(object, pending, row) != TCL_OK)
        return TCL_ERROR;
    size_t tokens = 0;
    for (auto &[name, row] : pending.states)
      if (auto condition = row.getCondition())
        tokens += condition.getTokens().size();
    if (pending.states.size() > 256 || tokens > 65536)
      return error("group catalog exceeds 256 states or 65536 tokens");
    pending.complete |= complete;
    pending.stateScope = scope;
    group = std::move(pending);
    Tcl_ResetResult(interp);
    return TCL_OK;
  }

  bool crossingSelectors(Tcl_Obj *entry, SmallVector<Attribute> &selectors) {
    std::vector<std::string> names;
    if (!list(entry, names))
      return false;
    auto *context = module.getContext();
    for (StringRef name : names) {
      std::string path = object(name);
      bool port = !path.empty() && queries.isPort(path);
      if (path.empty() ||
          (!port && !isa<slangir::InstanceSymbolOp>(objects.at(path)))) {
        error("crossing selector requires an HDL instance or port: " + name);
        return false;
      }
      auto selector = upf::CrossingSelectorAttr::get(
          context, StringAttr::get(context, path), port);
      if (!llvm::is_contained(selectors, selector))
        selectors.push_back(selector);
    }
    return true;
  }

  int addStateTransitions(Tcl_Size objc, Tcl_Obj *const objv[]) {
    StringRef object;
    SmallVector<Tcl_Obj *> rows;
    std::set<std::string> flags;
    StringRef kind;
    for (Tcl_Size i = 1; i < objc; ++i) {
      StringRef word = Tcl_GetString(objv[i]);
      if (word == "-transition") {
        if (++i == objc)
          return error("missing value for -transition");
        rows.push_back(objv[i]);
      } else if (word == "-supply" || word == "-group") {
        if (!kind.empty())
          return error("add_state_transition requires one object kind");
        kind = word;
      } else if (word == "-update" || word == "-complete") {
        if (!flags.insert(word.str()).second)
          return error("duplicate UPF option " + word);
      } else if (word.starts_with('-'))
        return error("unsupported add_state_transition option: " + word);
      else {
        if (!object.empty())
          return error("add_state_transition requires one object name");
        object = word;
      }
    }
    if (object.empty())
      return error("add_state_transition requires an object name");
    std::string key = supplySetKey(object);
    auto group = stateGroups.find(key);
    auto set = supplySets.find(key);
    StringRef targetScope;
    if (kind != "-supply" && group != stateGroups.end())
      targetScope = group->second.scope;
    else if (kind != "-group" && set != supplySets.end())
      targetScope = set->second.scope;
    else if (kind == "-group")
      return error("unknown transition power state group: " + object);
    else
      return error("unknown transition supply set or handle: " + object);
    if (!accessScope(targetScope, true))
      return TCL_ERROR;
    auto existing = transitionCatalogs.find(key);
    bool update = flags.count("-update");
    if (existing == transitionCatalogs.end() && update)
      return error("add_state_transition -update requires a previous catalog");
    if (existing != transitionCatalogs.end() && !update)
      return error("subsequent add_state_transition commands require -update");
    TransitionCatalog catalog = update
                                    ? existing->second
                                    : TransitionCatalog{scope, {}, false,
                                                        declarationLocation()};
    if (catalog.scope != scope)
      return error("transition updates must use the original execution scope");
    if (catalog.complete)
      return error("cannot update a complete state transition catalog");
    for (Tcl_Obj *row : rows)
      if (parseTransition(row, catalog) != TCL_OK)
        return TCL_ERROR;
    catalog.complete = flags.count("-complete");
    transitionCatalogs.insert_or_assign(key, std::move(catalog));
    Tcl_ResetResult(interp);
    return TCL_OK;
  }
  int connectSupplySet(Tcl_Size objc, Tcl_Obj *const objv[]) {
    StringRef name = Tcl_GetString(objv[1]);
    auto key = supplySetKey(name);
    auto supply = supplySets.find(key);
    if (supply == supplySets.end())
      return error("unknown supply set: " + name);
    if (supply->second.handle)
      return error("connect_supply_set requires a named supply set; handle "
                   "extent selection is not implemented");
    if (!accessScope(supply->second.scope))
      return TCL_ERROR;
    SupplySetConnection connection{
        declarationLocation(), key, scope, top, {}, {}, {}, true};
    llvm::StringSet<> seen;
    auto select = [&](Tcl_Obj *value, std::vector<std::string> &out) {
      std::vector<std::string> names;
      if (!list(value, names))
        return TCL_ERROR;
      for (StringRef value : names) {
        std::string path = object(value);
        if (path.empty() || path == scope || !upf::isWithinPath(path, scope) ||
            !isa<slangir::InstanceSymbolOp>(objects.at(path)))
          return error(
              "connect_supply_set element must be a descendant instance: " +
              value);
        out.push_back(std::move(path));
      }
      return TCL_OK;
    };
    for (Tcl_Size index = 2; index < objc; ++index) {
      StringRef name = Tcl_GetString(objv[index]);
      if (name != "-connect" && !seen.insert(name).second)
        return error("duplicate UPF option " + name);
      if (name == "-transitive") {
        if (index + 1 < objc &&
            !StringRef(Tcl_GetString(objv[index + 1])).starts_with('-')) {
          int flag;
          if (Tcl_GetBooleanFromObj(interp, objv[++index], &flag) != TCL_OK)
            return TCL_ERROR;
          connection.transitive = flag;
        }
        continue;
      }
      if (name != "-elements" && name != "-exclude_elements" &&
          name != "-connect")
        return error("unsupported connect_supply_set option: " + name);
      if (++index == objc)
        return error("missing value for " + name);
      if (name == "-elements" || name == "-exclude_elements") {
        auto &dest = name == "-elements" ? connection.elements.emplace()
                                         : connection.excluded;
        if (select(objv[index], dest) != TCL_OK)
          return TCL_ERROR;
        continue;
      }
      Tcl_Size count;
      Tcl_Obj **entry;
      if (Tcl_ListObjGetElements(interp, objv[index], &count, &entry) != TCL_OK)
        return TCL_ERROR;
      if (count != 2)
        return error("-connect requires {supply_function pg_type_list}");
      StringRef role = Tcl_GetString(entry[0]);
      if (!llvm::is_contained(upf::getSupplyFunctionNames(), role))
        return error("unknown supply function: " + role);
      std::vector<std::string> types;
      if (!list(entry[1], types))
        return TCL_ERROR;
      auto &selected = connection.roles[role.str()];
      for (auto &type : types) {
        if (!upf::isSupplyPGType(type))
          return error("invalid PG port type: " + type);
        selected.insert(type);
      }
    }
    supplySetConnections.push_back(std::move(connection));
    Tcl_ResetResult(interp);
    return TCL_OK;
  }

  LogicalResult bindPGPorts() {
    if (supplySetConnections.empty())
      return success();
    auto bindings = supplyBindings;
    for (const auto &connection : supplySetConnections) {
      auto report = [&](const llvm::Twine &message) {
        emitError(connection.location) << message;
      };
      auto matches = [&](StringRef instance, ArrayRef<std::string> selected) {
        return llvm::any_of(selected, [&](StringRef item) {
          return connection.transitive ? upf::isWithinPath(instance, item)
                                       : instance == item;
        });
      };
      for (auto &path : hdlPorts) {
        auto instance = queries.parent(path);
        if (instance == connection.scope ||
            !upf::isWithinPath(instance, connection.scope) ||
            (connection.elements && !matches(instance, *connection.elements)) ||
            (!connection.elements && !connection.transitive &&
             queries.parent(instance) != connection.scope) ||
            matches(instance, connection.excluded) ||
            !attributes->boundary(path, connection.top).empty())
          continue;
        auto type = attributes->pgType(path);
        if (!type)
          continue;
        for (StringRef role : upf::getSupplyFunctionNames()) {
          // IEEE 1801-2018 4.5.4.6.2 and 6.15 (upf.txt:1989-1994,
          // 6428-6432,6447-6448): explicit role lists add connections; other
          // functions retain their default PG type.
          StringRef defaultType = role == "power"    ? "primary_power"
                                  : role == "ground" ? "primary_ground"
                                                     : role;
          auto selected = connection.roles.find(role.str());
          bool applies = selected == connection.roles.end()
                             ? type.getValue() == defaultType
                             : selected->second.contains(type.getValue());
          if (!applies)
            continue;
          if (supplyPortInfo.at(path).direction != SupplyPort::In) {
            report(
                "connect_supply_set requires a variable input supply port: " +
                path);
            return failure();
          }
          if (failed(bindSupply(
                  function(connection.set, role), path, bindings, report,
                  [&](const SupplyObject &first, const SupplyObject &second) {
                    return sameSupply(first, second, {}, nullptr, &bindings);
                  })))
            return failure();
        }
      }
    }
    supplyBindings = std::move(bindings);
    return success();
  }

  FailureOr<ArrayAttr> replaySelectors(Tcl_Obj *value) {
    if (!value)
      return ArrayAttr{};
    std::vector<std::string> names;
    if (!list(value, names))
      return failure();
    llvm::SetVector<Attribute> selectors;
    auto *context = module.getContext();
    for (StringRef name : names) {
      auto path = queries.resolve(name, scope, top);
      if (auto op = dyn_cast_or_null<slangir::ProceduralBlockSymbolOp>(
              queries.process(path))) {
        if (op.getProcedureKind() != slangir::ProceduralBlockKind::Initial) {
          error("replay selector is not an initial block: " + name);
          return failure();
        }
        auto owner = op->getAttrOfType<StringAttr>("hierarchical_name");
        if (!accessScope(owner.getValue()))
          return failure();
        selectors.insert(upf::ReplaySelectorAttr::get(
            context, {}, StringAttr::get(context, path)));
        continue;
      }
      path = object(name);
      if (path.empty() || !isa<slangir::InstanceSymbolOp>(objects.at(path))) {
        error("replay selector is not an instance or named initial block: " +
              name);
        return failure();
      }
      selectors.insert(upf::ReplaySelectorAttr::get(
          context, StringAttr::get(context, path), {}));
    }
    return ArrayAttr::get(context, selectors.getArrayRef());
  }

  FailureOr<FlatSymbolRefAttr> replayDomain(Tcl_Obj *value) {
    if (!value)
      return FlatSymbolRefAttr{};
    StringRef name = Tcl_GetString(value);
    std::string path = key(name);
    auto found = domains.find(path);
    if (found == domains.end() || found->second.composite) {
      error("replay requires a known physical power domain: " + name);
      return failure();
    }
    if (!accessScope(found->second.scope))
      return failure();
    return FlatSymbolRefAttr::get(module.getContext(), path);
  }

  FailureOr<SmallVector<std::string>> replayModelInstances(StringRef name) {
    llvm::StringSet<> definitions;
    module.walk([&](slangir::DefinitionSymbolOp record) {
      StringAttr identity =
          record->getAttrOfType<StringAttr>("hierarchical_name");
      StringAttr declared = record->getAttrOfType<StringAttr>("name");
      if (identity && ((declared && declared.getValue() == name) ||
                       identity.getValue() == name))
        definitions.insert(identity.getValue());
    });
    if (definitions.size() != 1) {
      error("unknown or ambiguous replay model: " + name);
      return failure();
    }
    StringRef identity = definitions.begin()->getKey();
    // IEEE 1801-2018 5.8 (upf.txt:4514-4523): a command within the model
    // applies to its instances. Outside the model, restrict it to the
    // design context above leaf boundaries.
    bool inside = model(scope) == identity;
    SmallVector<std::string> instances;
    for (auto &[path, op] : objects) {
      if (!isa<slangir::InstanceSymbolOp>(op) || model(path) != identity)
        continue;
      if (!inside && (!upf::isWithinPath(path, top) || attributes->leaf(path) ||
                      !attributes->boundary(path, top, true).empty()))
        continue;
      instances.push_back(path);
    }
    return instances;
  }

  int replayControl(Tcl_Size objc, Tcl_Obj *const objv[]) {
    Options opts;
    bool transitive = true;
    for (Tcl_Size index = 1; index < objc; ++index) {
      StringRef name = Tcl_GetString(objv[index]);
      if (name == "-transitive") {
        if (!opts.try_emplace(name.str(), nullptr).second)
          return error("duplicate UPF option " + name);
        if (index + 1 < objc &&
            !StringRef(Tcl_GetString(objv[index + 1])).starts_with('-')) {
          int flag;
          if (Tcl_GetBooleanFromObj(interp, objv[++index], &flag) != TCL_OK)
            return TCL_ERROR;
          transitive = flag;
        }
        continue;
      }
      if (name != "-elements" && name != "-exclude_elements" &&
          name != "-model" && name != "-domain" &&
          name != "-controlling_domain")
        return error("unsupported sim_replay_control option: " + name);
      if (++index == objc)
        return error("missing value for " + name);
      if (!opts.try_emplace(name.str(), objv[index]).second)
        return error("duplicate UPF option " + name);
    }
    if (!opts.count("-elements") && !opts.count("-domain") &&
        !opts.count("-model"))
      return error("sim_replay_control requires -elements, -domain or -model");
    auto find = [&](const char *name) -> Tcl_Obj * {
      auto entry = opts.find(name);
      return entry == opts.end() ? nullptr : entry->second;
    };
    auto location = declarationLocation();
    auto *context = module.getContext();
    StringAttr modelName;
    SmallVector<std::string> instances{scope};
    if (auto model = find("-model")) {
      StringRef name = Tcl_GetString(model);
      modelName = StringAttr::get(context, name);
      auto matched = replayModelInstances(name);
      if (failed(matched))
        return TCL_ERROR;
      instances = std::move(*matched);
    }
    std::string previousScope = scope, previousTop = top;
    auto restore = llvm::scope_exit([&] {
      scope = previousScope;
      top = previousTop;
    });
    SmallVector<ReplayDeclaration> pending;
    for (auto &instance : instances) {
      // IEEE 1801-2018 6.57 (upf.txt:12506-12512): model-specific
      // arguments resolve from the model instance's topmost scope.
      if (modelName)
        scope = top = instance;
      auto elements = replaySelectors(find("-elements"));
      if (failed(elements))
        return TCL_ERROR;
      auto excluded = replaySelectors(find("-exclude_elements"));
      if (failed(excluded))
        return TCL_ERROR;
      auto domain = replayDomain(find("-domain"));
      if (failed(domain))
        return TCL_ERROR;
      auto controller = replayDomain(find("-controlling_domain"));
      if (failed(controller))
        return TCL_ERROR;
      if (modelName && !*elements) {
        auto target = upf::ReplaySelectorAttr::get(
            context, StringAttr::get(context, instance), {});
        *elements = ArrayAttr::get(context, {target});
      }
      if (!*excluded)
        *excluded = ArrayAttr::get(context, {});
      pending.push_back({location, *elements, *excluded, *domain, *controller,
                         transitive, modelName});
    }
    replayDeclarations.append(pending);
    Tcl_ResetResult(interp);
    return TCL_OK;
  }

  int run(StringRef command, Tcl_Size objc, Tcl_Obj *const objv[]) {
    if (command == "sim_assertion_control")
      return assertionControl(objc, objv);
    Options opts;
    // IEEE 1801-2018 5.11: command failures are Tcl errors, so catch/proc
    // libraries observe the same error path as direct command invocations.
    if (objc < 2 && command != "upf_version")
      return error("missing argument for " + command);
    if (command == "set_design_attributes")
      return attributes->set(interp, objc, objv, scope, top,
                             declarationLocation());
    if (command == "set_port_attributes")
      return attributes->setPorts(
          interp, objc, objv, scope, top, declarationLocation(),
          [&](StringRef name) -> FailureOr<std::string> {
            auto id = supplySetKey(name);
            if (id.empty())
              return failure();
            if (!supplySets.count(id)) {
              error("unknown port supply set or handle: " + name);
              return failure();
            }
            return id;
          });
    if (command == "set_retention")
      return setRetention(objc, objv);
    if (command == "set_retention_elements")
      return setRetentionElements(objc, objv);
    if (command == "upf_version") {
      if (objc > 2 || (objc == 2 && StringRef(Tcl_GetString(objv[1])) != "3.1"))
        return error(
            "this UPF frontend targets IEEE 1801-2018 (upf_version 3.1)");
      Tcl_SetObjResult(interp, Tcl_NewStringObj("3.1", -1));
      return TCL_OK;
    }
    if (command == "set_partial_on_translation") {
      // IEEE 1801-2018 6.47: one global setting across all files/scopes.
      // Repeating the setting is idempotent; a caught conflict preserves it.
      if (objc != 2)
        return error("usage: set_partial_on_translation OFF|FULL_ON");
      StringRef spelling = Tcl_GetString(objv[1]);
      upf::PartialOnTranslation next;
      if (spelling == "OFF")
        next = upf::PartialOnTranslation::Off;
      else if (spelling == "FULL_ON")
        next = upf::PartialOnTranslation::FullOn;
      else
        return error("PARTIAL_ON translation must be OFF or FULL_ON");
      if (partialOnTranslation && *partialOnTranslation != next)
        return error(
            "conflicting global PARTIAL_ON translation (IEEE 1801-2018 6.47)");
      partialOnTranslation = next;
      Tcl_SetObjResult(interp,
                       Tcl_NewStringObj(spelling.data(), spelling.size()));
      return TCL_OK;
    }
    if (command == "set_design_top") {
      // IEEE 1801-2018 6.42/4.3.7: this identifies the written-for MODULE;
      // it does not relocate the tool-established design-top instance/scope.
      if (objc != 2)
        return error("usage: set_design_top design_top_module");
      std::string name = Tcl_GetString(objv[1]);
      if (name.empty())
        return error("design top module must not be empty");
      designModule = name;
      Tcl_ResetResult(interp);
      return TCL_OK;
    }
    if (command == "set_scope") {
      // IEEE 1801-2018 6.52: return the PREVIOUS design-relative scope, and
      // never allow '..' to leave the current design-top instance.
      if (objc != 2)
        return error("usage: set_scope instance");
      if (top.empty())
        return error("UPF requires a unique elaborated design top; select one "
                     "with --top");
      std::string previous = rooted(scope);
      StringRef requested = Tcl_GetString(objv[1]);
      if (requested == "..") {
        if (scope == top)
          return error("set_scope .. cannot leave the design top");
        scope = queries.parent(scope);
      } else {
        std::string next = object(requested);
        if (next.empty() || !queries.isScope(next))
          return error("design scope not found: " +
                       StringRef(Tcl_GetString(objv[1])));
        if (attributes->leaf(next) && !upf::isWithinPath(top, next))
          return error("set_scope cannot enter a leaf cell outside its scoped "
                       "UPF context");
        scope = next;
      }
      Tcl_SetObjResult(interp, Tcl_NewStringObj(previous.c_str(), -1));
      return TCL_OK;
    }
    if (command == "load_upf") {
      // IEEE 1801-2018 6.33 and 8.3.1(a): scoped loads establish a fresh
      // top-instance/module/scope context for EACH requested instance.
      if (objc < 2 ||
          !options(objc, objv, 2, {"-scope", "-parameters"}, opts))
        return TCL_ERROR;
      SmallVector<LoadParameter> parameters;
      auto release = llvm::scope_exit([&] {
        for (auto parameter : parameters) {
          Tcl_DecrRefCount(parameter.name);
          if (parameter.defaultValue)
            Tcl_DecrRefCount(parameter.defaultValue);
        }
      });
      if (auto found = opts.find("-parameters");
          found != opts.end() &&
          readLoadParameters(found->second, parameters) != TCL_OK)
        return TCL_ERROR;
      std::string oldFile = file;
      auto restoreFile = llvm::scope_exit([&] { file = oldFile; });
      file = Tcl_GetString(objv[1]);
      if (!opts.count("-scope")) {
        int result = evaluateLoadedFile(parameters);
        if (result == TCL_OK)
          Tcl_ResetResult(interp);
        return result;
      }
      std::vector<std::string> instances;
      if (!list(opts["-scope"], instances))
        return TCL_ERROR;
      std::string oldScope = scope, oldTop = top, oldModel = designModule;
      auto restore = llvm::scope_exit([&] {
        scope = oldScope;
        top = oldTop;
        designModule = oldModel;
      });
      for (auto &instance : instances) {
        scope = oldScope;
        top = oldTop;
        if (StringRef(instance).starts_with('/'))
          return error(
              "load_upf -scope requires names rooted in current scope");
        std::string next = object(instance);
        if (next.empty() || objects.at(next)->getName().getStringRef() !=
                                "slang.symbol.instance")
          return error("load_upf scope not found: " + instance);
        scope = top = next;
        contexts.insert(top);
        designModule = model(next);
        scopedLoads.push_back(next);
        auto closeLoad = llvm::scope_exit([&] { scopedLoads.pop_back(); });
        int result = evaluateLoadedFile(parameters);
        if (result != TCL_OK)
          return result;
      }
      Tcl_ResetResult(interp);
      return TCL_OK;
    }
    if (top.empty())
      return error(
          "UPF requires a unique elaborated design top; select one with --top");
    if (command == "save_upf") {
      if (objc < 2)
        return error("usage: save_upf file_name [-scope instance]");
      if (!options(objc, objv, 2, {"-scope"}, opts))
        return TCL_ERROR;
      Tcl_Size length;
      const char *path = Tcl_GetStringFromObj(objv[1], &length);
      StringRef fileName(path, length);
      if (fileName.empty() || fileName.contains('\0'))
        return error("save_upf requires a nonempty file name");
      std::string savedScope = scope;
      if (auto target = opts.find("-scope"); target != opts.end()) {
        StringRef instance = Tcl_GetString(target->second);
        savedScope = object(instance);
        if (savedScope.empty() ||
            !isa<slangir::InstanceSymbolOp>(objects.at(savedScope)))
          return error("save_upf scope not found: " + instance);
      }
      savedIntent.request(fileName.str(), std::move(savedScope),
                          declarationLocation());
      Tcl_ResetResult(interp);
      return TCL_OK;
    }
    if (command == "sim_replay_control")
      return replayControl(objc, objv);
    if (command == "connect_supply_set")
      return connectSupplySet(objc, objv);
    if (command == "find_objects")
      return queries.find(interp, objc, objv, scope, top, supplyPortInfo,
                          *attributes);
    if (command == "create_power_domain" ||
        command == "create_composite_domain") {
      if (!creationScope(scope))
        return TCL_ERROR;
      RepeatedOptions repeated{{"-supply", {}}};
      if (objc < 2 || !options(objc, objv, 2,
                               {"-elements", "-exclude_elements", "-supply",
                                "-update", "-atomic", "-subdomains"},
                               opts, &repeated, {"-update", "-atomic"}))
        return TCL_ERROR;
      if (!identifier(Tcl_GetString(objv[1])))
        return TCL_ERROR;
      std::string id = key(Tcl_GetString(objv[1]));
      auto found = domains.find(id);
      bool update = opts.count("-update");
      if (update && found == domains.end())
        return error("cannot update an unknown power domain");
      if (!update && found != domains.end())
        return error("duplicate power domain; use -update");
      if (update && opts.count("-atomic"))
        return error(
            "power-domain -atomic is not refinable (IEEE 1801-2018 6.20)");
      Domain dom = update ? found->second : Domain{};
      bool composite = command == "create_composite_domain" ||
                       opts.count("-subdomains") || dom.composite;
      if (composite &&
          (opts.count("-elements") || opts.count("-exclude_elements") ||
           opts.count("-atomic")))
        return error(
            "composite domains do not accept element selections or -atomic");
      if (update && composite && !dom.composite) {
        bool auxiliary = llvm::any_of(supplySets, [&](const auto &entry) {
          return entry.second.owner == dom.name && entry.first != dom.primary;
        });
        if (dom.hasElements || dom.hasExcluded || dom.atomic || auxiliary ||
            !dom.switchOutput.empty() || !dom.isolations.empty() ||
            !dom.repeaters.empty() ||
            !dom.retentions.empty())
          return error(
              "composite subdomains conflict with an existing physical "
              "domain definition");
      }
      dom.composite = composite;
      if (update) {
        if (dom.scope != scope)
          return error(
              "power-domain updates require the original execution scope");
      } else {
        if (hasNamedSet(Tcl_GetString(objv[1])))
          return error("power domain name conflicts with a supply set");
        if (hasNamedObject(Tcl_GetString(objv[1])))
          return error("power domain name conflicts with an existing object");
        dom.location = declarationLocation();
        dom.name = id;
        dom.scope = scope;
        dom.atomic = opts.count("-atomic");
        dom.primary =
            supplySetKey(std::string(Tcl_GetString(objv[1])) + ".primary");
      }
      // 5.9/6.20: preserve omitted versus explicit empty selections. Elements
      // aggregate as a set, and a later file may complete an empty base.
      dom.hasElements |= opts.count("-elements");
      dom.hasExcluded |= opts.count("-exclude_elements");
      auto selectors = [&](StringRef option, auto &aggregate) {
        auto found = opts.find(option.str());
        if (found == opts.end())
          return true;
        std::vector<std::string> names;
        if (!list(found->second, names))
          return false;
        for (auto &name : names) {
          std::string path = object(name);
          if (path.empty() || objects.at(path)->getName().getStringRef() !=
                                  "slang.symbol.instance") {
            error("power-domain element is not a design instance: " + name);
            return false;
          }
          if (!llvm::is_contained(aggregate, path))
            aggregate.push_back(path);
        }
        return true;
      };
      if (!selectors("-elements", dom.elements) ||
          !selectors("-exclude_elements", dom.excluded))
        return TCL_ERROR;
      if (opts.count("-subdomains")) {
        std::vector<std::string> names;
        if (!list(opts["-subdomains"], names))
          return TCL_ERROR;
        for (auto &name : names) {
          std::string child = key(name);
          if (child == id)
            return error("a composite domain cannot contain itself");
          if (!domains.count(child))
            return error("unknown composite subdomain: " + name);
          if (!accessScope(domains.at(child).scope))
            return TCL_ERROR;
          if (!llvm::is_contained(dom.subdomains, child))
            dom.subdomains.push_back(child);
        }
      }
      // A later update can introduce a back edge. Check the staged graph
      // before reserving handles or committing electrical associations.
      std::set<std::string> seen;
      std::vector<std::string> pending = dom.subdomains;
      while (!pending.empty()) {
        std::string child = std::move(pending.back());
        pending.pop_back();
        if (child == id)
          return error("cycle in composite domain composition");
        if (seen.insert(child).second) {
          auto &children = domains.at(child).subdomains;
          pending.insert(pending.end(), children.begin(), children.end());
        }
      }
      std::map<std::string, SupplySet> handles;
      auto makeHandle = [&](const std::string &id) {
        if (supplySets.count(id) || handles.count(id))
          return;
        SupplySet handle;
        handle.scope = scope;
        handle.handle = true;
        handle.owner = dom.name;
        // 8.3.2: subordinate objects retain their creation execution scope.
        handle.updateScope = scope;
        handle.location = dom.location;
        if (id == dom.primary)
          handle.required = {"power", "ground"};
        handles.emplace(id, std::move(handle));
      };
      makeHandle(dom.primary);
      std::vector<std::pair<std::string, std::string>> associations;
      for (auto option : repeated["-supply"]) {
        std::vector<std::string> fields;
        if (!list(option, fields))
          return TCL_ERROR;
        if (fields.empty() || fields.size() > 2)
          return error("domain supply requires {handle [supply_set]}");
        if (!identifier(fields[0]))
          return TCL_ERROR;
        if (composite && fields[0] != "primary")
          return error("composite domains only have the primary supply handle");
        if (dom.retentions.count(fields[0]) || dom.isolations.count(fields[0]) ||
            dom.repeaters.count(fields[0]))
          return error("domain supply handle conflicts with a strategy: " +
                       fields[0]);
        std::string id =
            supplySetKey(std::string(Tcl_GetString(objv[1])) + "." + fields[0]);
        makeHandle(id);
        if (fields.size() == 2)
          associations.emplace_back(id, supplySetKey(fields[1]));
      }
      for (auto &[a, b] : associations)
        if (!supplySets.count(b) && !handles.count(b))
          return error("unknown supply set: " + b);
      std::string primary = dom.primary;
      // 5.10: a caught failure must preserve the extent, handle identities,
      // catalogs and all associations; commit only after every row validates.
      auto commit = [&] {
        domains.insert_or_assign(id, std::move(dom));
        supplySets.insert(handles.begin(), handles.end());
        setAssociations.insert(setAssociations.end(), associations.begin(),
                               associations.end());
        for (auto &[a, b] : associations)
          if (a == primary || b == primary)
            markPrimaryAssociations({a, b});
        int result = composite ? propagateStrategies() : TCL_OK;
        if (result == TCL_OK)
          Tcl_ResetResult(interp);
        return result;
      };
      if (composite && !compositeStrategies.empty())
        return strategyTransaction(commit);
      return commit();
    }
    if (command == "create_power_state_group") {
      // IEEE 1801-2018 6.21 (upf.txt:7253-7272): a group is a separate
      // catalog owned by the current scope, with no physical supply or domain.
      if (objc != 2)
        return error("usage: create_power_state_group group_name");
      StringRef name = Tcl_GetString(objv[1]);
      if (!identifier(name) || !creationScope(scope))
        return TCL_ERROR;
      if (hasNamedObject(name))
        return error(
            "power state group name conflicts with an existing object");
      stateGroups.try_emplace(
          supplySetKey(name),
          StateGroup{scope, declarationLocation(), {}, {}, false, {}});
      Tcl_SetObjResult(interp, objv[1]);
      return TCL_OK;
    }
    if (command == "add_state_transition")
      return addStateTransitions(objc, objv);
    if (command == "add_power_state") {
      // IEEE 1801-2018 5.10/6.5: stage catalog, command scope, requirements
      // and completion together. A caught error commits none of those fields.
      StringRef objectName;
      bool sawObject = false;
      bool update = false, complete = false;
      StringRef kind;
      std::vector<Tcl_Obj *> rows;
      for (Tcl_Size i = 1; i < objc; ++i) {
        StringRef word = Tcl_GetString(objv[i]);
        if (word == "-state") {
          if (++i == objc)
            return error("missing value for -state");
          rows.push_back(objv[i]);
        } else if (word == "-update") {
          if (update)
            return error("duplicate UPF option -update");
          update = true;
        } else if (word == "-complete") {
          if (complete)
            return error("duplicate UPF option -complete");
          complete = true;
        } else if (word == "-supply" || word == "-group" || word == "-domain") {
          if (kind == word)
            return error("duplicate UPF option " + word);
          if (!kind.empty())
            return error("add_power_state requires one object kind");
          kind = word;
        } else if (word.starts_with('-'))
          return error("unsupported add_power_state option: " + word);
        else if (sawObject)
          return error("add_power_state requires one object name");
        else {
          objectName = word;
          sawObject = true;
        }
      }
      if (objectName.empty())
        return error(kind == "-group"
                         ? "add_power_state requires a power state group name"
                         : "add_power_state requires a supply set or handle");
      std::string id = supplySetKey(objectName);
      if (kind != "-supply") {
        auto group = stateGroups.find(id);
        if (group != stateGroups.end() &&
            (kind.empty() ||
             (kind == "-domain") == !group->second.domain.empty()))
          return addGroupStates(id, group->second, rows, update, complete);
        if (kind == "-group")
          return error("unknown power state group: " + objectName);
        auto domain = domains.find(key(objectName));
        if (domain != domains.end()) {
          StateGroup catalog{
              domain->second.scope, declarationLocation(), {}, {}, false,
              domain->first};
          int result = addGroupStates(id, catalog, rows, update, complete);
          if (result == TCL_OK)
            stateGroups.try_emplace(id, std::move(catalog));
          return result;
        }
        if (kind == "-domain")
          return error("unknown power-state domain: " + objectName);
      }
      auto found = supplySets.find(id);
      if (found == supplySets.end())
        return error("unknown supply set or handle: " + objectName);
      if (!accessScope(found->second.scope, true))
        return TCL_ERROR;
      SupplySet set = found->second;
      if (set.stateScope && !update)
        return error("subsequent add_power_state commands require -update");
      if (set.stateScope && *set.stateScope != scope)
        return error(
            "power-state updates must use the original execution scope");
      bool first = !set.stateScope;
      set.stateScope = scope;
      bool touchesPredefined = false;
      for (auto row : rows) {
        std::vector<std::string> fields;
        if (!list(row, fields))
          return TCL_ERROR;
        if (!fields.empty() && (fields[0] == "ON" || fields[0] == "OFF"))
          touchesPredefined = true;
      }
      // 6.5.4's first ON examples omit -update; informative Annex E.4.4.3
      // requires it. Accept either first spelling for predefined states;
      // preserve normal command-history rules for new states/later calls.
      if (first && update && !touchesPredefined)
        return error(
            "a first command defining new power states must omit -update");
      Location stateLocation = declarationLocation();
      size_t catalogTokens = 0;
      for (auto &[name, state] : set.states)
        catalogTokens += state.tokenCount();
      for (auto row : rows) {
        std::vector<std::string> fields;
        if (!list(row, fields))
          return TCL_ERROR;
        if (fields.empty())
          return error("power state requires a name");
        std::string name = fields.front();
        auto hierarchy = hierarchicalParent(name);
        if (failed(hierarchy))
          return TCL_ERROR;
        if (name == "ERROR" || name == "UNDEFINED")
          return error("explicit edits of ERROR/UNDEFINED power states are not "
                       "implemented");
        bool predefined = name == "ON" || name == "OFF";
        if (!set.states.count(name) && set.states.size() == 256)
          return error(
              "power-state catalog exceeds 256 states or 65536 tokens");
        bool declared = set.states.count(name);
        SupplySet::State state;
        state.abstractState = *hierarchy;
        if (auto previous = set.states.find(name); previous != set.states.end())
          state = previous->second;
        else if (predefined)
          state.simstate =
              name == "ON" ? upf::Simstate::Normal : upf::Simstate::Corrupt;
        size_t oldTokens = state.tokenCount();
        std::set<std::string> options;
        for (size_t i = 1; i < fields.size(); ++i) {
          StringRef option = fields[i];
          if (!options.insert(option.str()).second)
            return error("duplicate power-state option: " + option);
          if (option == "-illegal" || option == "-legal") {
            if (options.count(option == "-legal" ? "-illegal" : "-legal"))
              return error(
                  "power state cannot specify both -legal and -illegal");
            if (state.illegal && option == "-legal")
              return error("illegal power states cannot be made legal");
            state.illegal = option == "-illegal";
          } else if (option == "-simstate") {
            if (++i == fields.size())
              return error("missing value for -simstate");
            upf::Simstate next;
            if (fields[i] == "NORMAL")
              next = upf::Simstate::Normal;
            else if (fields[i] == "CORRUPT")
              next = upf::Simstate::Corrupt;
            else if (fields[i] == "NOT_NORMAL")
              next = upf::Simstate::NotNormal;
            else
              return error("unsupported power-state simstate: " + fields[i]);
            if (state.simstate != upf::Simstate::Unspecified &&
                state.simstate != next &&
                !(state.simstate == upf::Simstate::NotNormal &&
                  next != upf::Simstate::Normal))
              return error("power-state simstate conflicts with its previous "
                           "definition");
            state.simstate = next;
          } else if (option == "-supply_expr") {
            if (++i == fields.size())
              return error("missing value for -supply_expr");
            auto resolve = [&](StringRef name) -> FailureOr<SupplyReference> {
              std::optional<SupplyObject> object;
              if (llvm::is_contained(upf::getSupplyFunctionNames(), name))
                object = function(id, name);
              else {
                name.consume_front("./");
                object = supply(name, true);
              }
              if (!object) {
                error("unknown supply expression reference: " + name);
                return failure();
              }
              SupplyReference reference{*object, {}, {}};
              if (object->kind == SupplyObject::Function) {
                StringRef field = StringRef(object->path).rsplit('.').second;
                if (*object != function(id, field)) {
                  error("supply expression cannot reference another supply "
                        "set's function (IEEE 1801-2018 6.5.6a)");
                  return failure();
                }
                reference.function = field.str();
                reference.required.insert(field.str());
              }
              return reference;
            };
            auto expression = parseSupplyExpression(
                fields[i], resolve,
                [&](const llvm::Twine &message) { error(message); });
            if (failed(expression))
              return TCL_ERROR;
            auto contradiction = contradictsSupplyExpression(
                *expression, [&](const SupplyObject &a, const SupplyObject &b) {
                  return sameSupply(a, b);
                });
            if (!contradiction)
              return error("supply-expression consistency check exceeds 256 "
                           "branches or 65536 work units");
            if (*contradiction)
              return error("contradictory supply expression (IEEE 1801-2018 "
                           "5.10/6.5.2)");
            if (state.condition &&
                !refinesSupplyExpression(
                    *state.condition, *expression,
                    [&](const SupplyObject &a, const SupplyObject &b) {
                      return sameSupply(a, b);
                    }))
              return error(
                  "conflicting or unsupported supply-expression refinement");
            set.required.insert(expression->required.begin(),
                                expression->required.end());
            state.condition = std::move(*expression);
            state.location = stateLocation;
          } else if (option == "-logic_expr") {
            if (++i == fields.size())
              return error("missing value for -logic_expr");
            // IEEE 1801-2018 6.5.2 and 6.5.6(b)
            // (upf.txt:5150-5154,5351-5355) permit HDL signal references.
            auto resolve = [&](StringRef name)
                -> FailureOr<upf::ExpressionTokenAttr> {
              auto signal = reference(name);
              if (failed(signal))
                return failure();
              return signal->token(module.getContext());
            };
            auto object = [&](StringRef path) -> FailureOr<FlatSymbolRefAttr> {
              if (supplySetKey(path) == id)
                return FlatSymbolRefAttr::get(module.getContext(), id);
              return FlatSymbolRefAttr{};
            };
            auto expression = parseUPFStateLogic(
                fields[i], module.getContext(), resolve, object,
                [&](const llvm::Twine &message) { error(message); });
            if (failed(expression))
              return TCL_ERROR;
            auto definition = extractRefinement(*expression, id, *hierarchy);
            if (failed(definition))
              return TCL_ERROR;
            auto [logic, parent] = *definition;
            if (llvm::any_of(logic.getTokens(), [](Attribute attr) {
                  return isa<upf::StateReferenceAttr>(attr);
                }))
              return error("supply power-state references require one positive "
                           "abstract state in the defining conjunction");
            if ((declared && state.abstractState != parent) ||
                (state.logicCondition &&
                 state.logicCondition.getTokens() != logic.getTokens()))
              return error(
                  "conflicting or unsupported logic-expression refinement");
            state.abstractState = parent;
            state.logicCondition =
                upf::ExpressionAttr::get(module.getContext(), logic.getTokens());
            state.location = stateLocation;
          } else
            return error("unsupported power-state option: " + option);
        }
        if (auto parent = state.abstractState) {
          if (name == "ON" || name == "OFF")
            return error("predefined ON and OFF cannot refine another state");
          if (parent.getValue() != "ON" && parent.getValue() != "OFF" &&
              !set.states.count(parent.str()))
            return error("unknown abstract power state " + parent.getValue());
        }
        if (set.complete && !predefined && !declared && !state.abstractState)
          return error("cannot add a fundamental power state after -complete");
        size_t newTokens = state.tokenCount();
        catalogTokens = catalogTokens - oldTokens + newTokens;
        if (catalogTokens > 65536)
          return error(
              "power-state catalog exceeds 256 states or 65536 tokens");
        set.states.insert_or_assign(name, std::move(state));
      }
      size_t tokens = 0;
      for (auto &[name, state] : set.states)
        tokens += state.tokenCount();
      if (set.states.size() > 256 || tokens > 65536)
        return error("power-state catalog exceeds 256 states or 65536 tokens");
      set.complete |= complete;
      supplySets.insert_or_assign(id, std::move(set));
      Tcl_ResetResult(interp);
      return TCL_OK;
    }
    if (command == "create_supply_set") {
      // IEEE 1801-2018 6.26/5.10: handles already exist, updates refine
      // rather than replace bindings, and repeated identical bindings are OK.
      bool update = false;
      std::vector<Tcl_Obj *> bindings;
      for (Tcl_Size i = 2; i < objc; ++i) {
        StringRef option = Tcl_GetString(objv[i]);
        if (option == "-update") {
          if (update)
            return error("duplicate UPF option -update");
          update = true;
        } else if (option == "-function") {
          if (++i == objc)
            return error("missing value for -function");
          bindings.push_back(objv[i]);
        } else
          return error("unsupported create_supply_set option: " + option);
      }
      StringRef local = Tcl_GetString(objv[1]);
      std::string id = supplySetKey(local);
      auto found = supplySets.find(id);
      if (found != supplySets.end() && !update)
        return error("existing supply set or handle requires -update");
      if (found != supplySets.end() && !accessScope(found->second.scope, true))
        return TCL_ERROR;
      if (found == supplySets.end()) {
        if (!creationScope(scope))
          return TCL_ERROR;
        if (update)
          return error("cannot update unknown supply set or handle");
        if (local.contains('.'))
          return error("unknown supply set handle");
        if (!identifier(local))
          return TCL_ERROR;
        if (hasNamedObject(local))
          return error("supply set name conflicts with an existing object");
      }
      SupplySet set = found == supplySets.end() ? SupplySet{} : found->second;
      if (set.updateScope && *set.updateScope != scope)
        return error(
            "supply set updates must use the original execution scope");
      set.updateScope = scope;
      if (found == supplySets.end()) {
        set.scope = scope;
        set.location = declarationLocation();
      }
      std::set<std::string> associated;
      for (auto binding : bindings) {
        std::vector<std::string> fields;
        if (!list(binding, fields))
          return TCL_ERROR;
        if (fields.size() != 2)
          return error(
              "supply function requires {function supply_net_or_port}");
        if (!llvm::is_contained(upf::getSupplyFunctionNames(), fields[0]))
          return error("unknown supply set function: " + fields[0]);
        auto object = supply(fields[1], true);
        if (!object)
          return error("unknown supply net, port, or function: " + fields[1]);
        if (!functionSupply(*object))
          return TCL_ERROR;
        auto [previous, inserted] = set.functions.emplace(fields[0], *object);
        if (!inserted && !sameSupply(previous->second, *object, id, &set))
          return error("supply function is already associated with a different "
                       "supply: " +
                       fields[0]);
        if (fields[0] == "power" || fields[0] == "ground")
          associated.insert(id);
        if (object->kind == SupplyObject::Function &&
            (StringRef(object->path).ends_with(".power") ||
             StringRef(object->path).ends_with(".ground")))
          associated.insert(StringRef(object->path).rsplit('.').first.str());
      }
      supplySets.insert_or_assign(id, std::move(set));
      markPrimaryAssociations(std::move(associated));
      Tcl_ResetResult(interp);
      return TCL_OK;
    }
    if (command == "set_variation") {
      if (!options(objc, objv, 1, {"-supply", "-range"}, opts))
        return TCL_ERROR;
      if (!opts.count("-supply") || !opts.count("-range"))
        return error("set_variation requires -supply and -range");
      std::vector<std::string> names;
      if (!list(opts.at("-supply"), names))
        return TCL_ERROR;
      if (names.empty())
        return error("set_variation requires at least one supply");
      Tcl_Size count;
      Tcl_Obj **range;
      if (Tcl_ListObjGetElements(interp, opts.at("-range"), &count, &range) !=
          TCL_OK)
        return TCL_ERROR;
      double low, high;
      if (count != 2)
        return error("set_variation -range requires two factors");
      if (Tcl_GetDoubleFromObj(interp, range[0], &low) != TCL_OK ||
          Tcl_GetDoubleFromObj(interp, range[1], &high) != TCL_OK)
        return TCL_ERROR;
      if (!std::isfinite(low) || !std::isfinite(high) || low > high)
        return error("set_variation requires a finite, ordered range");
      SupplyVariationDeclaration declaration{
          {}, low, high, declarationLocation()};
      for (const auto &name : names) {
        auto object = supply(name, /*allowPort=*/true);
        if (!object)
          return error("unknown variation supply port, net or function: " +
                       name);
        declaration.supplies.push_back(std::move(*object));
      }
      supplyVariations.push_back(std::move(declaration));
      if (validateCurrentEquivalenceConstraints() != TCL_OK) {
        supplyVariations.pop_back();
        return TCL_ERROR;
      }
      Tcl_ResetResult(interp);
      return TCL_OK;
    }
    if (command == "set_correlated") {
      if (!options(objc, objv, 1, {"-nets", "-sets"}, opts))
        return TCL_ERROR;
      if (opts.count("-nets") + opts.count("-sets") != 1)
        return error("set_correlated requires exactly one of -nets or -sets");
      bool useSets = opts.count("-sets");
      Tcl_Size count;
      Tcl_Obj **groups;
      if (Tcl_ListObjGetElements(interp, opts.at(useSets ? "-sets" : "-nets"),
                                 &count, &groups) != TCL_OK)
        return TCL_ERROR;
      SmallVector<SupplyCorrelationDeclaration> declarations;
      Location loc = declarationLocation();
      for (Tcl_Size i = 0; i != count; ++i) {
        std::vector<std::string> names;
        if (!list(groups[i], names))
          return TCL_ERROR;
        if (names.size() < 2)
          return error("set_correlated requires at least two supplies per group");
        SupplyCorrelationDeclaration first{{}, loc}, ground{{}, loc};
        for (const auto &name : names) {
          if (useSets) {
            std::string key = supplySetKey(name);
            if (!supplySets.count(key))
              return error("unknown correlation supply set or handle: " + name);
            // IEEE 1801-2018 6.40 (upf.txt:9506-9515) correlates like
            // functions independently, so power and ground stay separate.
            first.supplies.push_back(function(key, "power"));
            ground.supplies.push_back(function(key, "ground"));
          } else {
            auto object = supply(name, /*allowPort=*/true);
            if (!object)
              return error("unknown correlation supply port, net or function: " +
                           name);
            first.supplies.push_back(std::move(*object));
          }
        }
        declarations.push_back(std::move(first));
        if (useSets)
          declarations.push_back(std::move(ground));
      }
      llvm::append_range(supplyCorrelations, std::move(declarations));
      Tcl_ResetResult(interp);
      return TCL_OK;
    }
    if (command == "set_equivalent") {
      bool functionOnly = false, interchangeable = true,
           sawInterchangeable = false;
      for (Tcl_Size i = 1; i < objc; ++i) {
        StringRef option = Tcl_GetString(objv[i]);
        if (option == "-function_only") {
          if (functionOnly)
            return error("duplicate UPF option -function_only");
          functionOnly = true;
        } else if (option == "-interchangeable") {
          if (sawInterchangeable)
            return error("duplicate UPF option -interchangeable");
          sawInterchangeable = true;
          if (i + 1 < objc &&
              !StringRef(Tcl_GetString(objv[i + 1])).starts_with('-')) {
            int flag;
            if (Tcl_GetBooleanFromObj(interp, objv[++i], &flag) != TCL_OK)
              return TCL_ERROR;
            interchangeable = flag;
          }
        } else if (option == "-nets" || option == "-sets") {
          if (++i == objc)
            return error("missing value for " + option);
          if (!opts.emplace(option.str(), objv[i]).second)
            return error("duplicate UPF option " + option);
        } else
          return error("unsupported set_equivalent option: " + option);
      }
      if (opts.count("-nets") + opts.count("-sets") != 1)
        return error("set_equivalent requires exactly one of -nets or -sets");
      bool fullSets = opts.count("-sets");
      std::vector<std::string> names;
      if (!list(opts.at(fullSets ? "-sets" : "-nets"), names))
        return TCL_ERROR;
      if (names.size() < 2 || names.size() > 4096)
        return error("set_equivalent requires between 2 and 4096 supplies");
      size_t cost = names.size() * 7;
      for (const auto &name : names)
        cost += name.size();
      if (cost > 1048576 - supplyEquivalenceCost)
        return error(
            "supply equivalence declarations exceed 1048576 work units");
      SupplyEquivalenceDeclaration declaration;
      declaration.location = declarationLocation();
      declaration.kind = !functionOnly ? upf::SupplyEquivalenceKind::Electrical
                         : interchangeable
                             ? upf::SupplyEquivalenceKind::Interchangeable
                             : upf::SupplyEquivalenceKind::Functional;
      for (const auto &name : names) {
        if (name.size() > 65536)
          return error("supply equivalence name exceeds 64 KiB");
        if (fullSets) {
          auto id = supplySetKey(name);
          if (id.empty() || !supplySets.count(id))
            return error("unknown equivalence supply set or handle: " + name);
          declaration.sets.push_back(std::move(id));
        } else {
          auto object = supply(name, true);
          if (!object)
            return error("unknown equivalence supply port, net or function: " +
                         name);
          declaration.supplies.push_back(*object);
        }
      }
      // Electrical declarations imply interchangeability even when FALSE was
      // written without -function_only (6.44). Keep all validation
      // transactional.
      supplyEquivalences.push_back(std::move(declaration));
      if (validateCurrentEquivalenceConstraints() != TCL_OK) {
        supplyEquivalences.pop_back();
        return TCL_ERROR;
      }
      supplyEquivalenceCost += cost;
      Tcl_ResetResult(interp);
      return TCL_OK;
    }
    if (command == "associate_supply_set") {
      // 6.10: electrical links persist independently of per-set state tables.
      if (!options(objc, objv, 2, {"-handle"}, opts))
        return TCL_ERROR;
      std::vector<std::string> names;
      if (!list(objv[1], names))
        return TCL_ERROR;
      if (opts.count("-handle"))
        names.push_back(value(opts, "-handle").str());
      if (names.size() < 2)
        return error("supply association requires at least two supply sets");
      for (auto &name : names) {
        name = supplySetKey(name);
        if (!supplySets.count(name))
          return error("unknown supply set or handle: " + name);
      }
      if (opts.count("-handle") && !supplySets.at(names.back()).handle)
        return error("-handle requires a supply set handle");
      std::optional<std::pair<std::string, std::string>> binding;
      if (opts.count("-handle") &&
          !supplySets.at(names.back()).strategy.empty()) {
        std::set<std::string> suppliers(names.begin(), names.end() - 1);
        suppliers.erase(names.back());
        if (suppliers.size() > 1)
          return error("strategy supply handle cannot associate more than one "
                       "supply set: " +
                       names.back());
        if (!suppliers.empty()) {
          binding = std::make_pair(names.back(), *suppliers.begin());
          if (!strategyBinding(binding->first, binding->second))
            return TCL_ERROR;
        }
      }
      SmallVector<std::pair<std::string, std::string>> links;
      for (auto &name : ArrayRef(names).drop_front())
        if (name != names.front())
          links.emplace_back(names.front(), name);
      setAssociations.insert(setAssociations.end(), links.begin(), links.end());
      if (binding) {
        auto &target = supplySets.at(binding->first);
        target.binding = binding->second;
        target.explicitStrategySupply = true;
      }
      markPrimaryAssociations(
          std::set<std::string>(names.begin(), names.end()));
      Tcl_ResetResult(interp);
      return TCL_OK;
    }
    if (command == "create_supply_net" || command == "create_supply_port") {
      // IEEE 1801-2018 6.24.1/6.25: -domain selects the declaration scope.
      // For nets it also records domain availability, which -reuse extends
      // without creating a second net or changing its electrical identity.
      if (objc < 2)
        return error("supply declaration requires a name");
      if (command == "create_supply_net") {
        if (!options(objc, objv, 2, {"-domain", "-resolve", "-reuse"}, opts,
                     nullptr, {"-reuse"}))
          return TCL_ERROR;
      } else if (!options(objc, objv, 2, {"-domain", "-direction"}, opts))
        return TCL_ERROR;
      StringRef direction = value(opts, "-direction");
      if (!direction.empty() && direction != "in" && direction != "out" &&
          direction != "inout")
        return error("supply-port direction must be in, out, or inout");
      if (!identifier(Tcl_GetString(objv[1])))
        return TCL_ERROR;
      bool reuse = opts.count("-reuse");
      if (reuse && !opts.count("-domain"))
        return error("supply-net -reuse requires -domain");
      std::string previousScope = scope;
      auto restoreScope = llvm::scope_exit([&] { scope = previousScope; });
      Domain *owner = nullptr;
      if (opts.count("-domain")) {
        owner = domain(opts);
        if (!owner)
          return TCL_ERROR;
        scope = owner->scope;
      }
      if (!creationScope(scope))
        return TCL_ERROR;
      std::string name = key(Tcl_GetString(objv[1]));
      if (reuse) {
        auto found = domainNets.find(name);
        if (found == domainNets.end())
          return error("supply-net -reuse requires an existing net created "
                       "with -domain in the same creation scope");
        const auto &original = found->second;
        if (original.scope != scope || original.owner == owner->name)
          return error("supply-net -reuse requires another power domain in "
                       "the same creation scope");
        if (opts.count("-resolve") &&
            value(opts, "-resolve") != original.resolution)
          return error("supply-net -reuse resolution conflicts with the "
                       "original net");
        // Repeated reuse by an already admitted domain is idempotent. The
        // original domain, scope and resolution are never replaced (6.24.1).
        found->second.domains.insert(owner->name);
        Tcl_ResetResult(interp);
        return TCL_OK;
      }
      if (opts.count("-resolve") && value(opts, "-resolve") != "unresolved")
        return error("only unresolved supply nets (-resolve unresolved) are "
                     "supported");
      bool declaresNet = command == "create_supply_net";
      auto &inventory = declaresNet ? nets : supplyPorts;
      auto &implemented = declaresNet ? hdlNets : hdlPorts;
      auto &confirmed = declaresNet ? confirmedHDLNets : confirmedHDLPorts;
      if (hasNamedSet(Tcl_GetString(objv[1])))
        return error("supply object name conflicts with a supply set");
      // IEEE 1801-2018 8.3.4 (upf.txt:13961-13970): confirm the same
      // object when a compatible HDL supply already implements this name.
      if (implemented.count(name)) {
        if (!declaresNet) {
          SupplyPort::Direction actual = supplyPortInfo.at(name).direction;
          StringRef expected = actual == SupplyPort::In    ? "in"
                               : actual == SupplyPort::Out ? "out"
                                                           : "inout";
          if (direction != expected)
            return error(
                "UPF supply-port direction disagrees with the HDL declaration");
        }
        if (!confirmed.insert(name).second)
          return error("duplicate supply object");
        if (declaresNet && owner)
          domainNets.emplace(
              name, DomainNet{scope, owner->name, "unresolved", {owner->name}});
        Tcl_ResetResult(interp);
        return TCL_OK;
      }
      if (inventory.count(name))
        return error("duplicate supply object");
      if (declaredHDLNames.count(name))
        return error("supply object name conflicts with an HDL object of a "
                     "different kind or type");
      if (hasNamedObject(Tcl_GetString(objv[1]), true))
        return error("supply object name conflicts with an existing object");
      inventory.insert(name);
      if (declaresNet && owner)
        domainNets.emplace(
            name, DomainNet{scope, owner->name, "unresolved", {owner->name}});
      if (!declaresNet)
        supplyPortInfo[name] = {direction == "out"     ? SupplyPort::Out
                                : direction == "inout" ? SupplyPort::InOut
                                                       : SupplyPort::In,
                                false};
      return TCL_OK;
    }
    if (command == "connect_supply_net") {
      if (objc < 2 || !options(objc, objv, 2, {"-ports"}, opts))
        return TCL_ERROR;
      auto net = supply(Tcl_GetString(objv[1]));
      if (!net)
        return error("unknown supply net");
      std::vector<std::string> ports;
      if (!opts.count("-ports"))
        return error("connect_supply_net requires -ports");
      if (!list(opts["-ports"], ports))
        return TCL_ERROR;
      for (auto &port : ports) {
        if (!supplyPorts.count(key(port)) || !supply(port, true))
          return error("unknown supply port: " + port);
        if (supplyPortInfo.at(key(port)).direction == SupplyPort::InOut)
          return error("inout supply connections are not implemented: " + port);
      }
      auto bindings = supplyBindings;
      for (auto &port : ports)
        if (failed(bindSupply(
                *net, key(port), bindings,
                [&](const llvm::Twine &message) { error(message); },
                [&](const SupplyObject &a, const SupplyObject &b) {
                  return sameSupply(a, b, {}, nullptr, &bindings);
                })))
          return TCL_ERROR;
      supplyBindings = std::move(bindings);
      return TCL_OK;
    }
    if (command == "set_domain_supply_net") {
      // IEEE 1801-2018 6.43: both primary associations are required, they may
      // be made only once, and success returns the Tcl integer 1.
      if (objc < 2 ||
          !options(objc, objv, 2, {"-primary_power_net", "-primary_ground_net"},
                   opts))
        return TCL_ERROR;
      auto found = domains.find(key(Tcl_GetString(objv[1])));
      if (found == domains.end())
        return error("unknown power domain");
      if (!accessScope(found->second.scope))
        return TCL_ERROR;
      if (found->second.composite)
        return error("legacy supply association on composite domains is not "
                     "implemented");
      if (!opts.count("-primary_power_net") ||
          !opts.count("-primary_ground_net"))
        return error("both primary power and ground nets are required");
      if (found->second.primaryAssociated)
        return error("domain primary supply is already associated");
      // IEEE 1801-2018 5.5/6.43: this is equivalent to declaring a supply
      // set in the CALLER's scope and associating it with the domain handle.
      // Unlike create_supply_net/port/switch -domain, it never relocates the
      // source-name lookup to the domain's creation scope.
      auto power = supply(value(opts, "-primary_power_net"), true);
      auto ground = supply(value(opts, "-primary_ground_net"), true);
      if (!power || !ground)
        return error("unknown primary supply net");
      if (!functionSupply(*power) || !functionSupply(*ground))
        return TCL_ERROR;
      // 6.43 creates a fresh supplying set, not just two direct bindings on
      // PD.primary. Its unmodified 4.7.4 ON policy still requires FULL_ON
      // when PD.primary overrides ON to admit PARTIAL_ON or ignore ground.
      // Preserve the primary's catalog/scope and propagate all six functions
      // and their requiredness through the ordinary association path (6.10).
      std::string stem = "$legacy_primary:" + found->first;
      std::string local = stem;
      uint64_t suffix = 0;
      // The private spelling is not a UPF identifier, but can still coincide
      // with an escaped HDL declaration. Keep the caller namespace unique.
      while (hasNamedObject(local) ||
             declaredHDLNames.count(scope + ".\\" + local + " "))
        local = stem + "_" + std::to_string(++suffix);
      std::string supplierName = supplySetKey(local);
      SupplySet supplier;
      supplier.scope = scope;
      supplier.updateScope = scope;
      supplier.location = declarationLocation();
      supplier.functions = {{"power", *power}, {"ground", *ground}};
      supplier.privateSupplier = true;
      if (!supplySets.emplace(supplierName, std::move(supplier)).second)
        return error("implicit legacy primary supplier already exists");
      setAssociations.emplace_back(supplierName, found->second.primary);
      found->second.primaryAssociated = true;
      std::set<std::string> associated{found->second.primary, supplierName};
      for (auto object : {*power, *ground})
        if (object.kind == SupplyObject::Function &&
            (StringRef(object.path).ends_with(".power") ||
             StringRef(object.path).ends_with(".ground")))
          associated.insert(StringRef(object.path).rsplit('.').first.str());
      markPrimaryAssociations(std::move(associated));
      Tcl_SetObjResult(interp, Tcl_NewIntObj(1));
      return TCL_OK;
    }
    if (command == "create_power_switch") {
      // IEEE 1801-2018 6.22: -domain uses the owning domain's scope, and
      // control expressions reference the switch's declared control-port names.
      RepeatedOptions repeated{{"-input_supply_port", {}},
                               {"-control_port", {}},
                               {"-on_state", {}},
                               {"-on_partial_state", {}},
                               {"-error_state", {}},
                               {"-ack_port", {}},
                               {"-ack_delay", {}}};
      if (objc < 2 ||
          !options(objc, objv, 2,
                   {"-domain", "-input_supply_port", "-output_supply_port",
                    "-control_port", "-on_state", "-on_partial_state",
                    "-off_state", "-error_state", "-ack_port", "-ack_delay",
                    "-supply_set"},
                   opts, &repeated))
        return TCL_ERROR;
      Domain *dom = domain(opts);
      if (!dom)
        return TCL_ERROR;
      if (!identifier(Tcl_GetString(objv[1])))
        return TCL_ERROR;
      std::string previousScope = scope;
      auto restoreScope = llvm::scope_exit([&] { scope = previousScope; });
      scope = dom->scope;
      if (!creationScope(scope))
        return TCL_ERROR;
      if (hasNamedSet(Tcl_GetString(objv[1])))
        return error("power switch name conflicts with a supply set");
      if (!dom->switchOutput.empty())
        return error("one power switch per domain is supported");
      if (switches.count(key(Tcl_GetString(objv[1]))))
        return error("duplicate power switch");
      if (hasNamedObject(Tcl_GetString(objv[1])))
        return error("power switch name conflicts with an existing object");
      std::vector<std::string> output;
      if (repeated["-input_supply_port"].empty())
        return error("missing power-switch option -input_supply_port");
      if (!opts.count("-output_supply_port"))
        return error("missing power-switch option -output_supply_port");
      if (!list(opts["-output_supply_port"], output))
        return TCL_ERROR;
      if (output.size() != 2)
        return error("expected a bound output supply port");
      if (!identifier(output[0]))
        return TCL_ERROR;
      auto outputSupply = supply(output[1]);
      if (!outputSupply)
        return error("power switch references an unknown supply net");
      std::vector<std::pair<std::string, SupplyObject>> inputSupplies;
      llvm::StringSet<> inputNames;
      for (auto port : repeated["-input_supply_port"]) {
        std::vector<std::string> input;
        if (!list(port, input))
          return TCL_ERROR;
        if (input.size() != 2)
          return error("expected a bound input supply port");
        if (!identifier(input[0]))
          return TCL_ERROR;
        if (input[0] == output[0] || !inputNames.insert(input[0]).second)
          return error("duplicate power-switch port name: " + input[0]);
        auto source = supply(input[1]);
        if (!source)
          return error("power switch references an unknown supply net");
        if (*source == *outputSupply)
          return error("a switch must have distinct input and output supplies");
        inputSupplies.emplace_back(std::move(input[0]), std::move(*source));
      }
      std::map<std::string, ControlReference> aliases;
      for (auto port : repeated["-control_port"]) {
        std::vector<std::string> pair;
        if (!list(port, pair))
          return TCL_ERROR;
        if (pair.size() != 2)
          return error("control port requires {alias design_object}");
        if (!identifier(pair[0]))
          return TCL_ERROR;
        if (inputNames.contains(pair[0]) || pair[0] == output[0] ||
            aliases.count(pair[0]))
          return error("duplicate power-switch port name: " + pair[0]);
        auto resolved = reference(pair[1]);
        if (failed(resolved))
          return TCL_ERROR;
        // IEEE 1801-2018 6.22/10.6.1.11 model a switch control as a logic
        // port. Keep scalar bindings; direct vector references require the
        // explicit HDL-expression extension rather than inheriting net ranges.
        if (resolved->width != 1)
          return error("power-switch control port requires a one-bit integral "
                       "design object; reference vectors directly: " +
                       pair[1]);
        // A created UPF logic port is scalar unsigned logic (6.19/6.22).
        auto scalar =
            slangir::IntegralType::get(module.getContext(), 1, false, true, 0,
                                       0, slangir::IntegralFlavor::Logic);
        resolved->types =
            ArrayAttr::get(module.getContext(), {TypeAttr::get(scalar)});
        resolved->signs = DenseBoolArrayAttr::get(module.getContext(), {false});
        resolved->stage = 0;
        resolved->isSigned = false;
        aliases.emplace(pair[0], *resolved);
      }
      auto resolveControl =
          [&](StringRef name) -> FailureOr<upf::ExpressionTokenAttr> {
        auto found = aliases.find(name.str());
        if (found != aliases.end())
          return found->second.token(module.getContext());
        // IEEE 1801-2018 6.22 restricts switch expressions to control ports.
        // Direct HDL names use the broader 5.4 grammar only as an opt-in
        // extension; do not silently treat it as the command's standard form.
        if (!allowHDLExpressions) {
          error("unknown power-switch control port '" + name +
                "'; bind it with -control_port (direct HDL references require "
                "--upf-allow-hdl-expressions)");
          return failure();
        }
        auto resolved = reference(name, &aliases);
        if (failed(resolved))
          return failure();
        return resolved->token(module.getContext());
      };
      auto report = [&](const llvm::Twine &message) { error(message); };
      size_t count = repeated["-on_state"].size() +
                     repeated["-on_partial_state"].size() +
                     repeated["-error_state"].size() + opts.count("-off_state");
      if (count > 256)
        return error("power switch exceeds 256 states");
      std::set<std::string> stateNames;
      size_t tokens = 0;
      auto state = [&](Tcl_Obj *obj,
                       bool on) -> FailureOr<upf::SwitchStateAttr> {
        std::vector<std::string> fields;
        if (!list(obj, fields))
          return failure();
        if (fields.size() != (on ? 3u : 2u)) {
          error(on ? "on state requires {name input_supply_port expression}"
                   : "off/error state requires {name expression}");
          return failure();
        }
        if (!identifier(fields[0]))
          return failure();
        if (!stateNames.insert(fields[0]).second) {
          error("duplicate power-switch state name: " + fields[0]);
          return failure();
        }
        if (on && !inputNames.contains(fields[1])) {
          error("on-state references an unknown input supply port");
          return failure();
        }
        auto expression = parseUPFBooleanExpression(
            fields.back(), module.getContext(), resolveControl, report);
        if (failed(expression))
          return failure();
        tokens += expression->getTokens().size();
        if (tokens > 65536) {
          error("power switch exceeds 65536 expression tokens");
          return failure();
        }
        StringAttr inputPort;
        if (on && inputSupplies.size() > 1)
          inputPort = StringAttr::get(module.getContext(), fields[1]);
        return upf::SwitchStateAttr::get(
            module.getContext(),
            StringAttr::get(module.getContext(), fields[0]), *expression,
            inputPort);
      };
      SmallVector<Attribute> onStates, partialStates, errorStates;
      for (auto obj : repeated["-on_state"]) {
        auto parsed = state(obj, true);
        if (failed(parsed))
          return TCL_ERROR;
        onStates.push_back(*parsed);
      }
      for (auto obj : repeated["-on_partial_state"]) {
        auto parsed = state(obj, true);
        if (failed(parsed))
          return TCL_ERROR;
        partialStates.push_back(*parsed);
      }
      upf::SwitchStateAttr offState;
      if (auto found = opts.find("-off_state"); found != opts.end()) {
        auto parsed = state(found->second, false);
        if (failed(parsed))
          return TCL_ERROR;
        offState = *parsed;
      }
      for (auto obj : repeated["-error_state"]) {
        auto parsed = state(obj, false);
        if (failed(parsed))
          return TCL_ERROR;
        errorStates.push_back(*parsed);
      }
      std::string switchSupply;
      if (auto found = opts.find("-supply_set"); found != opts.end()) {
        StringRef name = Tcl_GetString(found->second);
        switchSupply = supplySetKey(name);
        if (!supplySets.count(switchSupply))
          return error("unknown switch supply set or handle: " + name);
      }
      // IEEE 1801-2018 6.22 (upf.txt:7530-7553) defaults the Boolean
      // value to 1. An explicit supply set powers all acknowledgments.
      if (!repeated["-ack_port"].empty() && switchSupply.empty())
        return error("switch acknowledgment ports require -supply_set");
      struct Ack {
        StringAttr target;
        upf::ExpressionAttr expression;
        IntegerAttr ticks;
        FloatAttr time;
      };
      std::map<std::string, Ack> acknowledgments;
      for (auto obj : repeated["-ack_port"]) {
        std::vector<std::string> fields;
        if (!list(obj, fields))
          return TCL_ERROR;
        if (fields.size() < 2 || fields.size() > 3)
          return error("acknowledgment port requires {name target [expression]}");
        if (!identifier(fields[0]))
          return TCL_ERROR;
        if (inputNames.contains(fields[0]) || fields[0] == output[0] ||
            aliases.count(fields[0]) || acknowledgments.count(fields[0]))
          return error("duplicate power-switch port name: " + fields[0]);
        Ack ack;
        if (!fields[1].empty()) {
          auto target = reference(fields[1]);
          if (failed(target))
            return TCL_ERROR;
          if (target->width != 1 || target->sourceWidth != 1)
            return error("acknowledgment target requires a scalar logic net or port");
          ack.target = StringAttr::get(module.getContext(), target->path);
        }
        auto expression = parseUPFBooleanExpression(
            fields.size() == 3 ? StringRef(fields[2]) : StringRef("1"),
            module.getContext(), resolveControl, report);
        if (failed(expression))
          return TCL_ERROR;
        ack.expression = *expression;
        acknowledgments.emplace(std::move(fields[0]), ack);
      }
      for (auto obj : repeated["-ack_delay"]) {
        std::vector<std::string> fields;
        if (!list(obj, fields))
          return TCL_ERROR;
        if (fields.size() != 2)
          return error("acknowledgment delay requires {port delay}");
        auto ack = acknowledgments.find(fields[0]);
        if (ack == acknowledgments.end())
          return error("delay references an unknown acknowledgment port: " +
                       fields[0]);
        if (ack->second.ticks || ack->second.time)
          return error("duplicate delay for acknowledgment port: " + fields[0]);
        if (failed(parseAcknowledgmentDelay(
                fields[1], ack->second.ticks, ack->second.time)))
          return TCL_ERROR;
      }
      // IEEE 1801-2018 6.24.3: unresolved supplies cannot have multiple
      // drivers. An output may supply a later switch (9.2.2-9.2.3,
      // upf.txt:14149-14154,14204-14214).
      for (auto &[name, other] : domains) {
        if (&other == dom || other.switchOutput.empty())
          continue;
        if (other.outputSupply == outputSupply)
          return error(
              "multiple switches drive the same unresolved supply net");
      }
      std::string switchName = key(Tcl_GetString(objv[1]));
      std::string outputPort = switchName + "." + output[0];
      if (supplyPorts.count(outputPort))
        return error("power-switch supply port already exists");
      auto bindings = supplyBindings;
      if (failed(bindSupply(*outputSupply, outputPort, bindings, report)))
        return TCL_ERROR;
      for (const auto &[name, source] : inputSupplies) {
        std::string path = switchName + "." + name;
        if (supplyPorts.count(path))
          return error("power-switch supply port already exists");
        if (failed(bindSupply(source, path, bindings, report)))
          return TCL_ERROR;
      }
      if (!switches.insert(switchName).second)
        return error("duplicate power switch");
      dom->on = std::move(onStates);
      dom->partial = std::move(partialStates);
      dom->off = offState;
      dom->errors = std::move(errorStates);
      dom->switchOutput = outputSupply->path;
      dom->switchLocation = declarationLocation();
      dom->switchSupply = std::move(switchSupply);
      for (const auto &[name, ack] : acknowledgments)
        dom->acknowledgments.push_back(upf::SwitchAcknowledgmentAttr::get(
            module.getContext(), StringAttr::get(module.getContext(), name),
            ack.expression, ack.target, ack.ticks, ack.time));
      dom->switchInputs = std::move(inputSupplies);
      dom->outputSupply = *outputSupply;
      dom->outputPort = outputPort;
      supplyPorts.insert(outputPort);
      for (const auto &[name, source] : dom->switchInputs) {
        std::string path = switchName + "." + name;
        supplyPorts.insert(path);
        supplyPortInfo[path] = {SupplyPort::In, false};
      }
      supplyPortInfo[outputPort] = {SupplyPort::Out, true};
      supplyBindings = std::move(bindings);
      return TCL_OK;
    }
    if (command == "set_repeater") {
      bool update = false;
      for (Tcl_Size index = 2; index < objc; ++index) {
        StringRef option = Tcl_GetString(objv[index]);
        if (option == "-update") {
          if (update)
            return error("duplicate UPF option -update");
          update = true;
          continue;
        }
        if (!llvm::is_contained(
                ArrayRef<StringRef>{"-domain", "-applies_to", "-elements",
                                    "-exclude_elements", "-repeater_supply"},
                option))
          return error("unsupported set_repeater option: " + option);
        if (++index == objc)
          return error("missing value for " + option);
        if (!opts.try_emplace(option.str(), objv[index]).second)
          return error("duplicate UPF option " + option);
      }
      auto *dom = domain(opts, true);
      if (!dom || !identifier(Tcl_GetString(objv[1])))
        return TCL_ERROR;
      StringRef direction = value(opts, "-applies_to");
      bool hasDirection = opts.count("-applies_to");
      // IEEE 1801-2018 6.49 (upf.txt:11288-11290) makes the filter
      // optional. Omission and other directions are parked for 0.4.0.
      if ((!update || hasDirection) && direction != "outputs") {
        StringRef form = direction;
        if (form.empty())
          form = hasDirection ? "empty" : "omitted";
        return error("unsupported set_repeater -applies_to form: " + form +
                     " (supported form: outputs)");
      }
      if (update && opts.count("-repeater_supply"))
        return error("repeater -update supports adding only element selectors");
      RepeaterEdit rule;
      rule.name = Tcl_GetString(objv[1]);
      rule.update = update;
      if (auto supply = value(opts, "-repeater_supply"); !supply.empty()) {
        rule.supply = supplySetKey(supply);
        if (!supplySets.count(rule.supply))
          return error("unknown repeater supply set or handle: " + supply);
      }
      if (auto elements = opts.find("-elements"); elements != opts.end())
        if (!crossingSelectors(elements->second, rule.elements.emplace()))
          return TCL_ERROR;
      if (auto excluded = opts.find("-exclude_elements");
          excluded != opts.end())
        if (!crossingSelectors(excluded->second, rule.excluded))
          return TCL_ERROR;
      return distributeStrategy(dom->name, std::move(rule));
    }
    if (command == "set_isolation") {
      bool diffSupplyOnly = true, useFunctionalEquivalence = true;
      bool noIsolation = false, update = false;
      std::set<std::string> booleans;
      constexpr StringRef unsupportedValues[] = {
          "-instance", "-name_prefix", "-name_suffix", "-isolation_power_net",
          "-isolation_ground_net"};
      StringRef unsupported;
      for (Tcl_Size i = 2; i < objc; ++i) {
        StringRef option = Tcl_GetString(objv[i]);
        if (option == "-no_isolation" || option == "-update") {
          if (!booleans.insert(option.str()).second)
            return error("duplicate UPF option " + option);
          (option == "-no_isolation" ? noIsolation : update) = true;
          continue;
        }
        if (option == "-force_isolation") {
          if (!booleans.insert(option.str()).second)
            return error("duplicate UPF option " + option);
          if (unsupported.empty())
            unsupported = option;
          continue;
        }
        if (option == "-diff_supply_only" ||
            option == "-use_functional_equivalence") {
          // 6.45 makes both omission and a bare option TRUE. Preserve the
          // next option, and stage the result until all validation succeeds.
          if (!booleans.insert(option.str()).second)
            return error("duplicate UPF option " + option);
          if (i + 1 < objc &&
              !StringRef(Tcl_GetString(objv[i + 1])).starts_with('-')) {
            int flag;
            if (Tcl_GetBooleanFromObj(interp, objv[++i], &flag) != TCL_OK)
              return TCL_ERROR;
            (option == "-diff_supply_only" ? diffSupplyOnly
                                           : useFunctionalEquivalence) = flag;
          }
          continue;
        }
        bool unsupportedValue = llvm::is_contained(unsupportedValues, option);
        if (unsupportedValue && unsupported.empty())
          unsupported = option;
        if (!unsupportedValue && !llvm::is_contained(
                ArrayRef<StringRef>{"-domain", "-isolation_signal",
                                    "-isolation_supply",
                                    "-isolation_sense", "-clamp_value",
                                    "-applies_to", "-location", "-elements",
                                    "-exclude_elements"},
                option))
          return error("unsupported UPF option '" + option +
                       "' in set_isolation");
        if (++i == objc)
          return error("missing value for " + option);
        if (!opts.emplace(option.str(), objv[i]).second)
          return error("duplicate UPF option " + option);
      }
      // IEEE 1801-2018 6.45 (upf.txt:10303-10305) requires this
      // diagnostic for combinations even if the other option is unavailable.
      if (noIsolation) {
        if (booleans.count("-force_isolation"))
          return error("-no_isolation cannot be combined with -force_isolation");
        for (StringRef option : {"-isolation_signal", "-isolation_sense",
                                 "-location", "-isolation_supply"})
          if (opts.count(option.str()))
            return error("-no_isolation cannot be combined with " + option);
        for (StringRef option : unsupportedValues)
          if (opts.count(option.str()))
            return error("-no_isolation cannot be combined with " + option);
      }
      if (!unsupported.empty())
        return error("unsupported UPF option '" + unsupported +
                     "' in set_isolation");
      Domain *dom = domain(opts, true);
      if (!dom)
        return TCL_ERROR;
      if (!identifier(Tcl_GetString(objv[1])))
        return TCL_ERROR;
      StringRef isolationName = Tcl_GetString(objv[1]);
      StringRef direction = value(opts, "-applies_to");
      StringRef placement = value(opts, "-location");
      if ((!noIsolation && !update &&
           (direction != "outputs" || placement != "parent")) ||
          (!direction.empty() && direction != "outputs") ||
          (!placement.empty() && placement != "parent"))
        return error("initial isolation support requires -applies_to outputs "
                     "-location parent");
      if (update &&
          (noIsolation || booleans.size() != 1 || opts.count("-isolation_signal") ||
           opts.count("-clamp_value") || opts.count("-isolation_supply") ||
           opts.count("-isolation_sense")))
        return error("isolation -update supports adding only element selectors");
      std::string isolation;
      if (!noIsolation && !update &&
          !control(value(opts, "-isolation_signal"), isolation))
        return TCL_ERROR;
      StringRef sense = value(opts, "-isolation_sense");
      if (!sense.empty() && sense != "high" && sense != "low")
        return error("isolation sense must be high or low");
      StringRef clamp = value(opts, "-clamp_value");
      // IEEE 1801-2018 6.45 (upf.txt:10190-10201) allows a latch clamp
      // independently of the supported constant-valued clamps.
      if (!noIsolation && !update && clamp != "0" && clamp != "1" &&
          clamp != "latch")
        return error("isolation clamp must be 0, 1, or latch");
      IsolationEdit edit;
      edit.name = isolationName.str();
      edit.scope = scope;
      edit.top = top;
      edit.location = declarationLocation();
      edit.control = std::move(isolation);
      edit.noIsolation = noIsolation;
      edit.update = update;
      if (auto elements = opts.find("-elements"); elements != opts.end())
        if (!crossingSelectors(elements->second, edit.elements.emplace()))
          return TCL_ERROR;
      if (auto excluded = opts.find("-exclude_elements");
          excluded != opts.end())
        if (!crossingSelectors(excluded->second, edit.excluded))
          return TCL_ERROR;
      edit.high = sense != "low";
      edit.clamp = clamp == "1";
      edit.latchClamp = clamp == "latch";
      // IEEE 1801-2018 6.45 (upf.txt:10181-10188,10225-10243):
      // preserve the supply order and distinguish an explicitly empty list
      // from the omitted option.
      if (auto supplies = opts.find("-isolation_supply"); supplies != opts.end()) {
        std::vector<std::string> names;
        if (!list(supplies->second, names))
          return TCL_ERROR;
        auto &resolved = edit.supplies.emplace();
        for (const auto &name : names) {
          auto key = supplySetKey(name);
          if (!supplySets.count(key))
            return error("unknown isolation supply set or handle: " + name);
          resolved.push_back(std::move(key));
        }
      }
      edit.diffSupplyOnly = diffSupplyOnly;
      edit.useFunctionalEquivalence = useFunctionalEquivalence;
      return distributeStrategy(dom->name, std::move(edit));
    }
    return error("unsupported UPF command: " + command);
  }
};
struct Command {
  Session *session;
  const char *name;
};
int dispatch(void *data, Tcl_Interp *, Tcl_Size objc, Tcl_Obj *const objv[]) {
  auto &command = *static_cast<Command *>(data);
  auto &session = *command.session;
  session.referenceFrames.push_back({session.scope, session.top, {}, {}, {}});
  int status = session.run(command.name, objc, objv);
  auto frame = std::move(session.referenceFrames.back());
  session.referenceFrames.pop_back();
  if (!frame.failure.empty())
    return session.error(frame.failure);
  bool persistent = !llvm::is_contained(
      ArrayRef<StringRef>{"set_scope", "set_design_top", "load_upf",
                          "find_objects", "upf_version", "save_upf"},
      StringRef(command.name));
  if (status == TCL_OK && persistent && !frame.references.empty()) {
    for (auto &reference : frame.references)
      if (!session.attributes->record(std::move(reference)))
        return session.error(
            "design attribute journal exceeds 1048576 work units");
  }
  if (status == TCL_OK && persistent)
    session.savedIntent.record(frame.scope, session.scopedLoads, command.name,
                               objc, objv);
  return status;
}
} // namespace
#endif
LogicalResult executeUPF(ModuleOp module, llvm::ArrayRef<std::string> paths,
                         StringRef resourceDir, StringRef executablePath,
                         bool allowHDLExpressions, bool assumePoweredInputs) {
  if (paths.empty())
    return success();
  module.getContext()->getOrLoadDialect<upf::UPFDialect>();
#ifndef TALOS_ENABLE_UPF
  return module.emitError(
      "UPF is disabled; configure with TALOS_ENABLE_UPF=ON");
#else
  static std::once_flag initialized;
  // IEEE 1801-2018 5.1: preserve full core introspection and relative
  // libraries.
  std::call_once(initialized,
                 [&] { Tcl_FindExecutable(executablePath.str().c_str()); });
  std::unique_ptr<Tcl_Interp, decltype(&Tcl_DeleteInterp)> interp(
      Tcl_CreateInterp(), Tcl_DeleteInterp);
  llvm::SmallString<256> library(resourceDir);
  llvm::sys::path::append(library, "tcl9.0");
  if (!llvm::sys::fs::is_directory(library))
    library = TALOS_TCL_LIBRARY_DIR;
  Tcl_SetVar(interp.get(), "tcl_library", library.c_str(), TCL_GLOBAL_ONLY);
  if (Tcl_Init(interp.get()) != TCL_OK)
    return module.emitError() << "could not initialize Tcl core: "
                              << Tcl_GetStringResult(interp.get());
  Session session(module, interp.get(), allowHDLExpressions);
  if (!session.attributesValid)
    return failure();
  std::vector<Command> commands;
  for (const char *name : {"upf_version",
                           "set_design_top",
                           "set_scope",
                           "find_objects",
                           "load_upf",
                           "save_upf",
                           "create_power_domain",
                           "create_composite_domain",
                           "create_supply_net",
                           "create_supply_port",
                           "connect_supply_net",
                           "connect_supply_set",
                           "set_domain_supply_net",
                           "create_power_switch",
                           "set_isolation",
                           "set_repeater",
                           "create_supply_set",
                           "associate_supply_set",
                           "set_equivalent",
                           "set_variation",
                           "set_correlated",
                           "create_power_state_group",
                           "sim_replay_control",
                           "add_power_state",
                           "add_state_transition",
                           "set_partial_on_translation",
                           "set_retention",
                           "set_retention_elements",
                           "sim_assertion_control",
                           "set_design_attributes",
                           "set_port_attributes"})
    commands.push_back({&session, name});
  for (auto &command : commands)
    Tcl_CreateObjCommand2(interp.get(), command.name, dispatch, &command,
                          nullptr);
  // Delete the interpreter while command client data and its design context
  // are still alive (command-deletion traces may execute Tcl).
  auto cleanup = llvm::scope_exit([&] { interp.reset(); });
  for (auto &path : paths) {
    session.file = path;
    if (Tcl_EvalFile(interp.get(), path.c_str()) != TCL_OK) {
      const char *details =
          Tcl_GetVar(interp.get(), "errorInfo", TCL_GLOBAL_ONLY);
      return emitError(FileLineColLoc::get(module.getContext(), path,
                                           Tcl_GetErrorLine(interp.get()), 1))
             << "UPF execution failed: "
             << (details ? details : Tcl_GetStringResult(interp.get()));
    }
  }
  if (session.partialOnTranslation)
    module->setAttr(upf::partialOnTranslationName,
                    upf::PartialOnTranslationAttr::get(
                        module.getContext(), *session.partialOnTranslation));
  for (auto &[name, domain] : session.domains)
    if (!domain.composite && !domain.hasElements)
      return emitError(domain.location.value_or(module.getLoc()))
             << "power domain requires -elements in its base or an update "
                "(IEEE 1801-2018 6.20): "
             << name;
  // 8.3.2: a base strategy may be completed by later -update calls, including
  // in another UPF file. Diagnose incompleteness only after all Tcl executes.
  for (auto &[domainName, domain] : session.domains)
    for (auto &[name, retention] : domain.retentions)
      if (!retention.noRetention && !retention.save && !retention.restore &&
          !retention.condition)
        return emitError(retention.location.value_or(module.getLoc()))
               << "retention requires a save/restore signal or retention "
                  "condition (IEEE 1801-2018 6.50)";
  if (failed(session.bindPGPorts()))
    return failure();
  SupplyFunctions functions;
  SupplyEquivalences equivalences;
  for (const auto &[name, domain] : session.domains)
    if (!domain.acknowledgments.empty()) {
      auto &required = session.supplySets.at(domain.switchSupply).required;
      required.insert("power");
      required.insert("ground");
    }
  for (const auto &[name, domain] : session.domains)
    for (auto &[strategyName, strategy] : domain.isolations)
      if (strategy.supplies)
        for (const auto &supply : *strategy.supplies) {
          auto &required = session.supplySets.at(supply).required;
          required.insert("power");
          required.insert("ground");
        }
  for (const auto &[name, domain] : session.domains)
    for (const auto &[strategyName, rule] : domain.repeaters) {
      auto &supply =
          session.supplySets.at(rule.supply.empty() ? domain.primary
                                                    : rule.supply);
      supply.required.insert("power");
      supply.required.insert("ground");
    }
  for (auto &[name, set] : session.supplySets) {
    for (StringRef function : upf::getSupplyFunctionNames())
      functions[name + "." + function.str()] = set.scope;
    for (auto &[function, object] : set.functions)
      equivalences.emplace_back(session.function(name, function), object);
  }
  for (auto &[a, b] : session.setAssociations)
    for (StringRef function : upf::getSupplyFunctionNames())
      equivalences.emplace_back(session.function(a, function),
                                session.function(b, function));
  for (auto &[name, domain] : session.domains)
    if (assumePoweredInputs && domain.outputSupply && !domain.primaryAssociated)
      // Preserve the old primary-output inference only in compatibility mode.
      equivalences.emplace_back(session.function(domain.primary, "power"),
                                *domain.outputSupply);
  std::string supplyError;
  // Infer usage before whole-set declarations merge corresponding fields.
  // Otherwise the constraint itself could short unused placeholders and erase
  // a required-function mismatch. Explicit NET declarations are connections,
  // not full-set required-function assertions, and participate in this base.
  SupplyEquivalences usageLinks = equivalences;
  std::set<std::string> constrainedSets;
  for (const auto &declaration : session.supplyEquivalences) {
    constrainedSets.insert(declaration.sets.begin(), declaration.sets.end());
    if (declaration.kind == upf::SupplyEquivalenceKind::Electrical &&
        declaration.sets.empty())
      for (const auto &supply : ArrayRef(declaration.supplies).drop_front())
        usageLinks.emplace_back(declaration.supplies.front(), supply);
  }
  bool constraintChanged;
  do {
    constraintChanged = false;
    for (const auto &[a, b] : session.setAssociations)
      if (constrainedSets.count(a) || constrainedSets.count(b)) {
        constraintChanged |= constrainedSets.insert(a).second;
        constraintChanged |= constrainedSets.insert(b).second;
      }
  } while (constraintChanged);
  auto usageAliases = classifySupplyAliases(
      session.nets, session.supplyPortInfo, functions, session.supplyBindings,
      usageLinks,
      [&](const llvm::Twine &message) { supplyError = message.str(); });
  if (failed(usageAliases))
    return module.emitError() << supplyError;
  auto usageRootFor = [&](const SupplyObject &object) {
    return usageAliases->at({object.kind, object.path});
  };
  size_t usageWork = 0;
  for (auto &[name, set] : session.supplySets)
    for (const auto &[stateName, state] : set.states)
      if (state.condition)
        for (const auto &token : state.condition->tokens) {
          if (usageWork > 1048576 - 7)
            return module.emitError(
                "supply requirement inference exceeds 1048576 work units");
          usageWork += 7;
          if (!token.reference || !token.reference->function.empty())
            continue;
          for (StringRef function : upf::getSupplyFunctionNames())
            if (usageRootFor(token.reference->object) ==
                usageRootFor(session.function(name, function)))
              set.required.insert(function.str());
        }
  bool requirementsChanged;
  do {
    requirementsChanged = false;
    for (const auto &[a, b] : session.setAssociations) {
      if (++usageWork > 1048576)
        return module.emitError(
            "supply requirement inference exceeds 1048576 work units");
      auto &left = session.supplySets.at(a).required;
      auto &right = session.supplySets.at(b).required;
      for (const auto &function : left)
        requirementsChanged |= right.insert(function).second;
      for (const auto &function : right)
        requirementsChanged |= left.insert(function).second;
    }
  } while (requirementsChanged);
  auto checkDeclaredRequired = [&]() -> LogicalResult {
    for (const auto &declaration : session.supplyEquivalences) {
      if (declaration.sets.empty())
        continue;
      const auto &required =
          session.supplySets.at(declaration.sets.front()).required;
      for (const auto &name : ArrayRef(declaration.sets).drop_front())
        if (session.supplySets.at(name).required != required)
          return emitError(declaration.location.value_or(module.getLoc()))
                 << "declared equivalent supply sets require identical "
                    "required functions";
    }
    return success();
  };
  if (failed(checkDeclaredRequired()))
    return failure();
  auto declaredElectrical = session.declaredElectricalSupplies();
  auto resolved = resolveSupplies(
      session.nets, session.supplyPortInfo, functions, session.supplyBindings,
      equivalences,
      [&](const llvm::Twine &message) { supplyError = message.str(); },
      declaredElectrical);
  if (failed(resolved))
    return module.emitError() << supplyError;
  // 4.5.4.7/4.5.5.3: binding an unused function does not make it required.
  // Propagate usage through existing explicit associations before testing
  // natural equivalence of composite primaries. Keep catalog provenance out
  // of the new physical propagation links (6.16).
  if (llvm::any_of(session.domains,
                   [](const auto &entry) { return entry.second.composite; })) {
    // Always check constraints against the topology before composition. A
    // later usage iteration must not bless rails merged by an earlier one.
    auto initial = *resolved;
    auto originalEquivalences = equivalences;
    auto protectedRoots = session.anonymousRetentionRoots(initial, functions,
                                                          originalEquivalences);
    if (failed(protectedRoots))
      return failure();
    std::set<unsigned> groundRoots;
    for (const auto &[name, set] : session.supplySets)
      groundRoots.insert(initial.functions.at(name + ".ground"));

    // A minimal declarative snapshot reuses the same relation closure as raw
    // MLIR. Its roots and proofs remain frozen before any implicit propagation.
    SmallVector<unsigned> interchangeable;
    for (unsigned id = 0; id < initial.roots.size(); ++id)
      interchangeable.push_back(id);
    if (!session.supplyEquivalences.empty()) {
      if (initial.roots.size() + session.supplySets.size() * 7 > 1048576)
        return module.emitError(
            "domain composition exceeds 1048576 work units");
      OwningOpRef<ModuleOp> snapshot(ModuleOp::create(module.getLoc()));
      OpBuilder facts(module.getContext());
      facts.setInsertionPointToStart(snapshot->getBody());
      auto symbol = [&](unsigned id) {
        return FlatSymbolRefAttr::get(
            module.getContext(), "__composition_supply_" + std::to_string(id));
      };
      for (unsigned id = 0; id < initial.roots.size(); ++id) {
        bool alwaysOn = protectedRoots->count(id);
        bool writable = initial.roots[id].writable && !alwaysOn;
        uint64_t value =
            alwaysOn || (assumePoweredInputs && writable)
                ? ((uint64_t(groundRoots.count(id) ? 0 : 1000000) << 2) | 1)
                : 0;
        upf::UPFSupplyOp::create(
            facts, module.getLoc(), symbol(id).getValue(),
            facts.getStrArrayAttr(
                {"/__composition_supply_" + std::to_string(id)}),
            writable, value, alwaysOn, StringAttr{});
      }
      std::map<std::string, std::set<std::string>> associated;
      for (const auto &[a, b] : session.setAssociations) {
        if (a == b)
          continue;
        associated[a].insert(b);
        associated[b].insert(a);
      }
      for (const auto &[name, set] : session.supplySets) {
        NamedAttrList fields;
        SmallVector<Attribute> required, populated, links;
        for (StringRef field : upf::getSupplyFunctionNames()) {
          fields.set(field,
                     symbol(initial.functions.at(name + "." + field.str())));
          populated.push_back(facts.getStringAttr(field));
        }
        for (const auto &field : set.required)
          required.push_back(facts.getStringAttr(field));
        for (const auto &other : associated[name])
          links.push_back(FlatSymbolRefAttr::get(module.getContext(), other));
        upf::UPFSupplySetOp::create(
            facts, module.getLoc(), name,
            fields.getDictionary(module.getContext()),
            facts.getArrayAttr(required), ArrayAttr{},
            facts.getArrayAttr(links), FlatSymbolRefAttr{}, false, StringAttr{},
            FlatSymbolRefAttr{}, facts.getArrayAttr(populated));
      }
      auto root = [&](const SupplyObject &object) {
        return object.kind == SupplyObject::Net ? initial.nets.at(object.path)
               : object.kind == SupplyObject::Port
                   ? initial.ports.at(object.path)
                   : initial.functions.at(object.path);
      };
      session.emitSupplyEquivalences(
          facts, module.getLoc(),
          [&](const SupplyObject &object) { return symbol(root(object)); });
      SupplyRelations relations(*snapshot);
      // A free placeholder's OFF default is not an independent source fact.
      // Final normalization checks all actual values after implicit binding.
      if (failed(relations.initialize(SupplyRelations::InitialValues::Defer)))
        return failure();
      // Snapshot roots were inserted in the original numeric order.
      for (unsigned id = 0; id < interchangeable.size(); ++id)
        interchangeable[id] = relations.interchangeableLeader(id);
    }
    SmallVector<bool> fixed;
    for (auto [id, root] : llvm::enumerate(initial.roots))
      fixed.push_back(root.explicitSource || protectedRoots->count(id));
    size_t compositionWork = 0;
    std::map<std::string, bool> primaryOrigins;
    auto derivedFromPrimary = [&](std::string path) -> std::optional<bool> {
      std::set<std::string> seen;
      bool result = false;
      while (seen.insert(path).second) {
        if (++compositionWork > 1048576)
          return std::nullopt;
        if (auto cached = primaryOrigins.find(path);
            cached != primaryOrigins.end()) {
          result = cached->second;
          break;
        }
        auto [name, role] = StringRef(path).rsplit('.');
        const auto &set = session.supplySets.at(name.str());
        auto found = set.functions.find(role.str());
        if (found == set.functions.end() ||
            (found->second.kind == SupplyObject::Function &&
             found->second.path == path)) {
          result = set.handle && !set.owner.empty() &&
                   session.domains.at(set.owner).primary == name;
          break;
        }
        if (found->second.kind != SupplyObject::Function)
          break;
        path = found->second.path;
      }
      // A named source-free alias cycle remains an independent abstract
      // identity. Syntax alone cannot turn it into an unbound primary.
      for (const auto &visited : seen)
        primaryOrigins[visited] = result;
      return result;
    };
    for (const auto &[name, set] : session.supplySets)
      if (!set.handle)
        for (StringRef role : upf::getSupplyFunctionNames()) {
          std::string path = name + "." + role.str();
          auto derived = derivedFromPrimary(path);
          if (!derived)
            return module.emitError(
                "domain composition exceeds 1048576 work units");
          if (!*derived)
            fixed[initial.functions.at(path)] = true;
        }
    std::map<std::string, unsigned> domainIndices;
    SmallVector<const Domain *> domainList;
    for (const auto &[name, domain] : session.domains) {
      if (1 + domain.subdomains.size() > 1048576 - compositionWork)
        return module.emitError(
            "domain composition exceeds 1048576 work units");
      compositionWork += 1 + domain.subdomains.size();
      domainIndices[name] = domainList.size();
      domainList.push_back(&domain);
    }
    llvm::IntEqClasses components(domainList.size());
    std::set<unsigned> participants;
    for (auto [index, domain] : llvm::enumerate(domainList))
      if (domain->composite) {
        participants.insert(index);
        for (const auto &child : domain->subdomains) {
          unsigned id = domainIndices.at(child);
          participants.insert(id);
          components.join(index, id);
        }
      }
    std::map<unsigned, SmallVector<const Domain *>> groups;
    for (unsigned id : participants)
      groups[components.findLeader(id)].push_back(domainList[id]);
    bool first = true;
    while (true) {
      bool added = false;
      for (auto &[name, set] : session.supplySets)
        for (auto &[stateName, state] : set.states)
          if (state.condition)
            for (auto &token : state.condition->tokens) {
              if (!token.reference || !token.reference->function.empty())
                continue;
              auto &object = token.reference->object;
              unsigned root = object.kind == SupplyObject::Net
                                  ? resolved->nets.at(object.path)
                              : object.kind == SupplyObject::Port
                                  ? resolved->ports.at(object.path)
                                  : resolved->functions.at(object.path);
              for (StringRef function : upf::getSupplyFunctionNames())
                if (constrainedSets.count(name)
                        ? usageRootFor(token.reference->object) ==
                              usageRootFor(session.function(name, function))
                        : root == resolved->functions.at(name + "." +
                                                         function.str()))
                  added |= set.required.insert(function.str()).second;
            }
      bool requirementsChanged;
      do {
        requirementsChanged = false;
        for (auto &[a, b] : session.setAssociations) {
          auto &left = session.supplySets.at(a).required;
          auto &right = session.supplySets.at(b).required;
          for (auto function : left)
            requirementsChanged |= right.insert(function).second;
          for (auto function : right)
            requirementsChanged |= left.insert(function).second;
        }
        added |= requirementsChanged;
      } while (requirementsChanged);
      if (failed(checkDeclaredRequired()))
        return failure();
      if (!first && !added)
        break;
      first = false;
      llvm::IntEqClasses composition(initial.roots.size());
      std::vector<std::optional<unsigned>> constrained(initial.roots.size());
      for (auto [index, value] : llvm::enumerate(fixed))
        if (value)
          constrained[index] = index;
      SupplyEquivalences compositionLinks;
      for (const auto &[group, members] : groups) {
        const Domain *representative = members.front();
        unsigned best = 0;
        const auto &required =
            session.supplySets.at(representative->primary).required;
        for (const Domain *domain : members) {
          const auto &set = session.supplySets.at(domain->primary);
          if (1 + required.size() > 1048576 - compositionWork)
            return module.emitError(
                "domain composition exceeds 1048576 work units");
          compositionWork += 1 + required.size();
          if (required != set.required)
            return emitError(domain->location.value_or(module.getLoc()))
                   << "composite primary supplies with different required "
                      "functions are not implemented (IEEE 1801-2018 "
                      "4.5.5.3/6.16): "
                   << domain->name;
          unsigned bound = 0;
          for (const auto &function : required)
            bound +=
                fixed[initial.functions.at(domain->primary + "." + function)];
          // Prefer one complete supplied tuple, then preserve the first stable
          // maximal partial tuple. Domain names determine ties, not edge order.
          if (bound > best) {
            best = bound;
            representative = domain;
          }
        }
        for (const auto &function : required) {
          unsigned chosen =
              initial.functions.at(representative->primary + "." + function);
          const Domain *donor = representative;
          if (!fixed[chosen])
            for (const Domain *domain : members) {
              unsigned root =
                  initial.functions.at(domain->primary + "." + function);
              if (fixed[root]) {
                chosen = root;
                donor = domain;
                break;
              }
            }
          for (const Domain *domain : members) {
            if (++compositionWork > 1048576)
              return module.emitError(
                  "domain composition exceeds 1048576 work units");
            unsigned original =
                initial.functions.at(domain->primary + "." + function);
            unsigned a = composition.findLeader(original);
            unsigned b = composition.findLeader(chosen);
            if (a == b)
              continue;
            if (constrained[a] && constrained[b]) {
              if (interchangeable[*constrained[a]] !=
                  interchangeable[*constrained[b]])
                return emitError(domain->location.value_or(module.getLoc()))
                       << "composite primary supplies are not electrically "
                          "equivalent or declared functionally equivalent and "
                          "interchangeable (IEEE 1801-2018 6.16): "
                       << domain->name << " and " << donor->name << " function "
                       << function;
              // Positive I evidence permits composition, not an electrical
              // short. A previously assigned unbound placeholder keeps its
              // first representative when another I alternative is visited.
              continue;
            }
            std::optional<unsigned> source =
                constrained[a] ? constrained[a] : constrained[b];
            constrained[composition.join(a, b)] = source;
            compositionLinks.emplace_back(
                session.function(domain->primary, function),
                session.function(donor->primary, function));
          }
        }
      }
      if (!compositionLinks.empty()) {
        equivalences = originalEquivalences;
        equivalences.insert(equivalences.end(), compositionLinks.begin(),
                            compositionLinks.end());
        resolved = resolveSupplies(
            session.nets, session.supplyPortInfo, functions,
            session.supplyBindings, equivalences,
            [&](const llvm::Twine &message) { supplyError = message.str(); },
            declaredElectrical);
        if (failed(resolved))
          return module.emitError() << supplyError;
      }
    }
  }
  auto &supplies = *resolved;
  auto rootFor = [&](const SupplyObject &object) {
    if (object.kind == SupplyObject::Function)
      return supplies.functions.at(object.path);
    if (object.kind == SupplyObject::Port)
      return supplies.ports.at(object.path);
    return supplies.nets.at(object.path);
  };
  for (auto &[name, set] : session.supplySets)
    for (auto &[stateName, state] : set.states) {
      if (!state.condition && !state.logicCondition)
        continue;
      if (state.simstate == upf::Simstate::Unspecified)
        return emitError(state.location.value_or(
                   set.location.value_or(module.getLoc())))
               << "active power states without a simstate require history "
                  "semantics and are not implemented: "
               << stateName;
      if (!state.condition)
        continue;
      bool powerOrGround = false;
      // Later bindings can make previously independent references equivalent.
      // Recheck 5.10/6.5.2 after resolving the final supply topology.
      auto contradiction = contradictsSupplyExpression(
          *state.condition, [&](const SupplyObject &a, const SupplyObject &b) {
            return rootFor(a) == rootFor(b);
          });
      if (!contradiction || *contradiction)
        return emitError(state.location.value_or(
                   set.location.value_or(module.getLoc())))
               << (!contradiction ? "supply-expression consistency check "
                                    "exceeds 256 branches or 65536 work units"
                                  : "contradictory supply expression (IEEE "
                                    "1801-2018 5.10/6.5.2)");
      for (auto &token : state.condition->tokens)
        if (token.reference) {
          const auto &reference = *token.reference;
          if (!reference.function.empty()) {
            powerOrGround |=
                reference.function == "power" || reference.function == "ground";
          } else {
            for (StringRef function : upf::getSupplyFunctionNames())
              if (rootFor(reference.object) ==
                  supplies.functions.at(name + "." + function.str())) {
                if (!constrainedSets.count(name) ||
                    usageRootFor(reference.object) ==
                        usageRootFor(session.function(name, function)))
                  set.required.insert(function.str());
                powerOrGround |= function == "power" || function == "ground";
              }
          }
        }
      if (!powerOrGround)
        return emitError(state.location.value_or(
                   set.location.value_or(module.getLoc())))
               << "supply expression must reference the set's power or ground "
                  "function (IEEE 1801-2018 6.5.6a)";
    }
  bool changed;
  do {
    changed = false;
    for (auto &[a, b] : session.setAssociations) {
      auto &left = session.supplySets.at(a).required;
      auto &right = session.supplySets.at(b).required;
      for (auto function : left)
        changed |= right.insert(function).second;
      for (auto function : right)
        changed |= left.insert(function).second;
    }
  } while (changed);
  if (failed(checkDeclaredRequired()))
    return failure();
  for (auto &[name, set] : session.supplySets)
    supplies.roots[supplies.functions.at(name + ".ground")].ground = true;
  struct DomainSupplies {
    unsigned power, ground;
    std::optional<unsigned> input;
  };
  std::map<std::string, DomainSupplies> domainSupplies;
  for (auto &[name, domain] : session.domains) {
    if (domain.composite)
      continue;
    unsigned power = supplies.functions.at(domain.primary + ".power");
    unsigned ground = supplies.functions.at(domain.primary + ".ground");
    std::optional<unsigned> input;
    if (!domain.switchOutput.empty()) {
      // IEEE 1801-2018 6.22 (upf.txt:7471-7477) selects each contribution
      // by its state and port. Preserve declaration order for the original
      // scalar input operand. The named input map drives multi-input lookup.
      input = rootFor(domain.switchInputs.front().second);
      unsigned output = supplies.ports.at(domain.outputPort);
      if (power != output) {
        if (!domain.primaryAssociated)
          return emitError(domain.location.value_or(module.getLoc()))
                 << "switchable domain requires an explicit primary supply "
                    "association with set_domain_supply_net (IEEE 1801-2018 "
                    "6.22/6.43)";
        return emitError(domain.location.value_or(module.getLoc()))
               << "switch output does not drive the domain primary supply";
      }
      for (const auto &[port, source] : domain.switchInputs)
        if (rootFor(source) == output)
          return emitError(domain.location.value_or(module.getLoc()))
                 << "power-switch input and output are electrically connected";
    } else if (!supplies.roots[power].writable) {
      return emitError(domain.location.value_or(module.getLoc()))
             << "sharing a switched supply across power domains is not "
                "implemented";
    }
    if (!supplies.roots[ground].writable)
      return emitError(domain.location.value_or(module.getLoc()))
             << "switched primary ground is not implemented";
    domainSupplies.emplace(name, DomainSupplies{power, ground, input});
  }
  OpBuilder builder(module.getContext());
  builder.setInsertionPointToEnd(module.getBody());
  if (session.attributes->hasPortAttributes()) {
    SmallVector<Attribute> roots;
    for (const auto &top : session.contexts)
      roots.push_back(builder.getStringAttr(top));
    upf::UPFContextsOp::create(builder, module.getLoc(),
                               builder.getArrayAttr(roots));
  }
  bool retentionHierarchy = !session.retentionElements.empty() ||
                            session.attributes->hasMacros() ||
                            session.attributes->hasPortAttributes();
  for (auto &[name, domain] : session.domains)
    retentionHierarchy |= !domain.retentions.empty();
  if (retentionHierarchy) {
    SmallVector<Attribute> scopes;
    for (auto &[path, object] : session.objects)
      if (session.queries.isScope(path))
        scopes.push_back(upf::HierarchyScopeAttr::get(
            module.getContext(), builder.getStringAttr(path),
            builder.getStringAttr(session.queries.parent(path)),
            object->getName().getStringRef() == "slang.symbol.instance"));
    upf::UPFHierarchyOp::create(builder, module.getLoc(),
                                builder.getArrayAttr(scopes));
  }
  auto selectorArray = [&](const auto &entries) {
    SmallVector<Attribute> result;
    for (auto &[path, attr] : entries)
      result.push_back(attr);
    return builder.getArrayAttr(result);
  };
  for (auto &[name, list] : session.retentionElements)
    upf::UPFRetentionElementsOp::create(
        builder, list.location.value_or(module.getLoc()), name, list.scope,
        selectorArray(list.elements), selectorArray(list.excluded),
        list.appliesTo ? upf::RetentionFilterAttr::get(module.getContext(),
                                                       *list.appliesTo)
                       : upf::RetentionFilterAttr{},
        list.purpose, list.transitive);
  if (failed(session.attributes->emit(builder)))
    return failure();
  auto supplySymbol = [&](unsigned id) {
    return FlatSymbolRefAttr::get(module.getContext(),
                                  "__upf_supply_" + std::to_string(id));
  };
  auto expressionAttr = [&](const SupplyExpression &expression,
                            StringRef owner) {
    SmallVector<Attribute> tokens;
    for (auto &token : expression.tokens) {
      FlatSymbolRefAttr supply;
      StringAttr function;
      IntegerAttr value;
      FloatAttr real;
      ArrayAttr origins;
      if (token.reference) {
        supply = supplySymbol(rootFor(token.reference->object));
        if (!token.reference->function.empty())
          function = builder.getStringAttr(token.reference->function);
        else if (!session.supplyEquivalences.empty()) {
          SmallVector<Attribute> roles;
          for (const auto &field : session.supplySets.at(owner.str()).required)
            if (rootFor(token.reference->object) ==
                supplies.functions.at(owner.str() + "." + field))
              roles.push_back(builder.getStringAttr(field));
          origins = builder.getArrayAttr(roles);
        }
      }
      using O = upf::SupplyExpressionOpcode;
      if (token.opcode == O::Boolean)
        value = builder.getIntegerAttr(builder.getI1Type(), token.value);
      if (token.opcode == O::StateValue)
        value = builder.getI32IntegerAttr(token.value);
      if (token.opcode == O::Real)
        real = builder.getF64FloatAttr(token.real);
      tokens.push_back(upf::SupplyExpressionTokenAttr::get(
          module.getContext(), token.opcode, supply, function, value, real,
          origins));
    }
    return upf::SupplyExpressionAttr::get(module.getContext(),
                                          builder.getArrayAttr(tokens));
  };
  std::map<std::string, std::set<std::string>> associated;
  for (auto &[a, b] : session.setAssociations) {
    if (a == b)
      continue;
    associated[a].insert(b);
    associated[b].insert(a);
  }
  auto anonymous =
      session.anonymousRetentionRoots(supplies, functions, equivalences);
  if (failed(anonymous))
    return failure();
  const auto &anonymousRoots = *anonymous;
  for (unsigned root : anonymousRoots)
    supplies.roots[root].writable = false;
  // Internal 6.43 suppliers contribute policy, but no additional public HDL
  // supply names or runtime lookups. Every function is associated with the
  // existing primary function, so it also introduces no physical supply root.
  std::set<std::string> privateSupplyNames;
  for (auto &[name, set] : session.supplySets)
    if (set.privateSupplier)
      for (StringRef function : upf::getSupplyFunctionNames()) {
        std::string handle = name + "." + function.str();
        privateSupplyNames.insert(handle);
        privateSupplyNames.insert(handle + "@upfSupplyNetT");
      }
  SmallVector<StringAttr> implemented(supplies.roots.size());
  SmallVector<std::pair<unsigned, std::string>> hdlInputs;
  for (const auto &[names, roots] :
       {std::pair{&session.hdlNets, &supplies.nets},
        std::pair{&session.hdlPorts, &supplies.ports}})
    for (const auto &name : *names) {
      auto found = roots->find(name);
      if (found == roots->end())
        return emitError(module.getLoc())
               << "HDL supply has no resolved root: " << name;
      // IEEE 1801-2018 4.5.4.3/6.15 (upf.txt:6428-6432) supplies
      // a descendant input from its HighConn root. It is a load even
      // when another compatible HDL variable implements the root.
      if (names == &session.hdlPorts &&
          session.supplyPortInfo.at(name).direction == SupplyPort::In &&
          session.supplyBindings.count({name, true})) {
        if (session.connectedHDLPorts.contains(name))
          return emitError(module.getLoc())
                 << "UPF supply input already has an HDL connection: " << name;
        hdlInputs.emplace_back(found->second, name);
        continue;
      }
      auto &object = implemented[found->second];
      if (object && object.getValue() != name)
        return emitError(module.getLoc())
               << "multiple implemented HDL supplies share a root: "
               << object.getValue() << " and " << name;
      object = builder.getStringAttr(name);
    }
  for (unsigned id = 0; id < supplies.roots.size(); ++id) {
    SmallVector<Attribute> names;
    for (auto &[name, root] : supplies.handles)
      if (root == id && !privateSupplyNames.count(name))
        names.push_back(builder.getStringAttr(name));
    auto root = supplies.roots[id];
    // Standard initialization is OFF, unspecified voltage (9.2.1). The old
    // FULL_ON-input prototype requires explicit compatibility mode.
    uint64_t initial =
        anonymousRoots.count(id) || (assumePoweredInputs && root.writable)
            ? ((uint64_t(root.ground ? 0 : 1000000) << 2) | 1)
            : 0;
    upf::UPFSupplyOp::create(
        builder, module.getLoc(), supplySymbol(id).getValue(),
        builder.getArrayAttr(names), root.writable, initial,
        anonymousRoots.count(id), implemented[id]);
  }
  for (auto &[root, port] : hdlInputs)
    upf::UPFHDLSupplyInputOp::create(builder, module.getLoc(),
                                     supplySymbol(root),
                                     builder.getStringAttr(port));
  for (auto &declaration : session.replayDeclarations)
    upf::UPFReplayOp::create(builder, declaration.location,
                             declaration.elements, declaration.excluded,
                             declaration.domain, declaration.controller,
                             declaration.transitive, declaration.model);
  for (auto &[name, group] : session.stateGroups) {
    SmallVector<Attribute> states;
    for (auto &[stateName, state] : group.states)
      states.push_back(state);
    auto owner = group.domain.empty()
                     ? FlatSymbolRefAttr{}
                     : FlatSymbolRefAttr::get(module.getContext(),
                                              group.domain);
    upf::UPFStateGroupOp::create(builder, group.location, name,
                                 builder.getArrayAttr(states), group.complete,
                                 owner);
  }
  for (auto &[name, set] : session.supplySets) {
    NamedAttrList bindings;
    SmallVector<Attribute> required, materialized;
    for (StringRef function : upf::getSupplyFunctionNames())
      materialized.push_back(builder.getStringAttr(function));
    for (StringRef function : upf::getSupplyFunctionNames())
      bindings.set(function, supplySymbol(supplies.functions.at(
                                 name + "." + function.str())));
    for (auto &function : set.required)
      required.push_back(builder.getStringAttr(function));
    SmallVector<Attribute> states, links;
    for (auto &[stateName, state] : set.states)
      states.push_back(upf::PowerStateAttr::get(
          module.getContext(), builder.getStringAttr(stateName),
          state.condition ? expressionAttr(*state.condition, name)
                          : upf::SupplyExpressionAttr{},
          state.simstate, state.illegal, state.logicCondition,
          state.abstractState));
    for (auto &other : associated[name])
      links.push_back(FlatSymbolRefAttr::get(module.getContext(), other));
    auto declaration = upf::UPFSupplySetOp::create(
        builder, set.location.value_or(module.getLoc()), name,
        bindings.getDictionary(module.getContext()),
        builder.getArrayAttr(required),
        states.empty() ? ArrayAttr{} : builder.getArrayAttr(states),
        links.empty() ? ArrayAttr{} : builder.getArrayAttr(links),
        set.owner.empty()
            ? FlatSymbolRefAttr{}
            : FlatSymbolRefAttr::get(module.getContext(), set.owner),
        set.complete,
        set.strategy.empty() ? StringAttr{}
                             : builder.getStringAttr(set.strategy),
        set.binding.empty()
            ? FlatSymbolRefAttr{}
            : FlatSymbolRefAttr::get(module.getContext(), set.binding),
        builder.getArrayAttr(materialized));
    if (set.privateSupplier)
      SymbolTable::setSymbolVisibility(declaration,
                                       SymbolTable::Visibility::Private);
  }
  for (auto &[name, domain] : session.domains) {
    if (domain.composite) {
      SmallVector<Attribute> children;
      for (auto &child : domain.subdomains)
        children.push_back(FlatSymbolRefAttr::get(module.getContext(), child));
      upf::UPFCompositeDomainOp::create(
          builder, domain.location.value_or(module.getLoc()),
          builder.getStringAttr(name), builder.getArrayAttr(children),
          FlatSymbolRefAttr::get(module.getContext(), domain.primary));
      continue;
    }
    llvm::SmallVector<Attribute> elements, excluded;
    for (auto &element : domain.elements)
      elements.push_back(builder.getStringAttr(element));
    for (auto &element : domain.excluded)
      excluded.push_back(builder.getStringAttr(element));
    // 6.20/9.5.1: retain role provenance. Global supply sets associated to
    // this primary can constrain its elements; a sibling domain's local
    // primary catalog does not acquire that role merely by sharing rails.
    std::vector<std::string> work{domain.primary};
    std::set<std::string> seen;
    SmallVector<Attribute> policies;
    while (!work.empty()) {
      auto id = std::move(work.back());
      work.pop_back();
      if (!seen.insert(id).second)
        continue;
      auto &view = session.supplySets.at(id);
      bool otherPrimary = !view.owner.empty() &&
                          session.domains.at(view.owner).primary == id &&
                          id != domain.primary;
      if (!otherPrimary && view.strategy.empty())
        policies.push_back(FlatSymbolRefAttr::get(module.getContext(), id));
      for (auto &next : associated[id])
        work.push_back(next);
    }
    SmallVector<Attribute> retentions;
    for (auto &[strategyName, retention] : domain.retentions) {
      auto selectors = [&](const auto &entries) {
        SmallVector<Attribute> result;
        for (auto &[path, attr] : entries)
          result.push_back(attr);
        return builder.getArrayAttr(result);
      };
      retentions.push_back(upf::RetentionAttr::get(
          module.getContext(), builder.getStringAttr(strategyName),
          builder.getStringAttr(retention.scope), selectors(retention.elements),
          selectors(retention.excluded),
          FlatSymbolRefAttr::get(module.getContext(),
                                 retention.retentionSupply),
          FlatSymbolRefAttr::get(module.getContext(), retention.primarySupply),
          !retention.hasElements, retention.noRetention, retention.save,
          retention.restore, retention.saveCondition,
          retention.restoreCondition, retention.condition,
          retention.location ? mlir::LocationAttr(*retention.location)
                             : mlir::LocationAttr{},
          retention.useRetentionAsPrimary,
          retention.retentionSupplyCorrupt.value_or(true),
          retention.saveRestoreCorrupt.value_or(true),
          builder.getStringAttr(retention.top)));
    }
    auto supplyRefs = [&](const IsolationEdit &strategy) -> ArrayAttr {
      if (!strategy.supplies)
        return {};
      SmallVector<Attribute> references;
      for (const auto &supply : *strategy.supplies)
        references.push_back(FlatSymbolRefAttr::get(module.getContext(), supply));
      return builder.getArrayAttr(references);
    };
    const IsolationEdit *legacy = nullptr;
    if (domain.isolations.size() == 1) {
      const auto &rule = domain.isolations.begin()->second;
      if (!rule.elements && rule.excluded.empty() && !rule.noIsolation)
        legacy = &rule;
    }
    SmallVector<Attribute> isolationStrategies;
    if (!legacy)
      for (const auto &[strategyName, rule] : domain.isolations)
        isolationStrategies.push_back(upf::IsolationStrategyAttr::get(
            module.getContext(), builder.getStringAttr(strategyName),
            builder.getStringAttr(rule.top),
            rule.noIsolation ? StringAttr{} : builder.getStringAttr(rule.control),
            rule.elements ? builder.getArrayAttr(*rule.elements) : ArrayAttr{},
            builder.getArrayAttr(rule.excluded), supplyRefs(rule),
            rule.noIsolation, rule.high, rule.diffSupplyOnly,
            rule.useFunctionalEquivalence, rule.latchClamp, rule.clamp));
    SmallVector<Attribute> repeaters;
    for (const auto &[strategyName, rule] : domain.repeaters) {
      auto supply = FlatSymbolRefAttr::get(
          module.getContext(), rule.supply.empty() ? domain.primary : rule.supply);
      repeaters.push_back(upf::RepeaterStrategyAttr::get(
          module.getContext(), builder.getStringAttr(strategyName),
          rule.elements ? builder.getArrayAttr(*rule.elements) : ArrayAttr{},
          builder.getArrayAttr(rule.excluded), supply));
    }
    DictionaryAttr switchInputs;
    if (domain.switchInputs.size() > 1) {
      NamedAttrList inputs;
      for (const auto &[port, supply] : domain.switchInputs)
        inputs.set(port, supplySymbol(rootFor(supply)));
      switchInputs = inputs.getDictionary(module.getContext());
    }
    upf::UPFDomainOp::create(
        builder, domain.location.value_or(module.getLoc()), name,
        builder.getArrayAttr(elements),
        supplySymbol(domainSupplies.at(name).power).getValue(),
        supplySymbol(domainSupplies.at(name).ground),
        domainSupplies.at(name).input
            ? supplySymbol(*domainSupplies.at(name).input)
            : FlatSymbolRefAttr{},
        FlatSymbolRefAttr::get(module.getContext(), domain.primary),
        builder.getArrayAttr(policies), builder.getArrayAttr(domain.on),
        domain.partial.empty() ? ArrayAttr{}
                               : builder.getArrayAttr(domain.partial),
        domain.off,
        domain.errors.empty() ? ArrayAttr{}
                              : builder.getArrayAttr(domain.errors),
        legacy ? builder.getStringAttr(legacy->control) : StringAttr{},
        !legacy || legacy->high, legacy ? legacy->clamp : 0,
        retentions.empty() ? ArrayAttr{} : builder.getArrayAttr(retentions),
        legacy ? builder.getStringAttr(legacy->name) : StringAttr{},
        !legacy || legacy->diffSupplyOnly,
        excluded.empty() ? ArrayAttr{} : builder.getArrayAttr(excluded),
        upf::DomainExtentAttr{}, domain.atomic,
        legacy ? builder.getStringAttr(legacy->top) : StringAttr{},
        FlatSymbolRefAttr{}, !legacy || legacy->useFunctionalEquivalence,
        legacy && legacy->latchClamp ? builder.getUnitAttr() : UnitAttr{},
        legacy ? supplyRefs(*legacy) : ArrayAttr{},
        domain.switchLocation ? LocationAttr(*domain.switchLocation)
                              : LocationAttr{},
        switchInputs,
        domain.switchSupply.empty()
            ? FlatSymbolRefAttr{}
            : FlatSymbolRefAttr::get(module.getContext(), domain.switchSupply),
        domain.acknowledgments.empty()
            ? ArrayAttr{}
            : builder.getArrayAttr(domain.acknowledgments),
        isolationStrategies.empty() ? ArrayAttr{}
                                    : builder.getArrayAttr(isolationStrategies),
        repeaters.empty() ? ArrayAttr{} : builder.getArrayAttr(repeaters));
  }
  session.emitSupplyEquivalences(builder, module.getLoc(),
                                 [&](const SupplyObject &supply) {
                                   return supplySymbol(rootFor(supply));
                                 });
  for (const auto &[key, catalog] : session.transitionCatalogs) {
    std::set<std::string> legal;
    auto setLegality = [&](const std::string &name, bool illegal) {
      if (illegal)
        legal.erase(name);
      else
        legal.insert(name);
    };
    if (auto set = session.supplySets.find(key); set != session.supplySets.end()) {
      legal = {"ON", "OFF"};
      for (const auto &[name, state] : set->second.states) {
        bool illegal = state.illegal;
        for (auto parent = state.abstractState; parent && !illegal;) {
          auto found = set->second.states.find(parent.str());
          if (found == set->second.states.end())
            break;
          illegal |= found->second.illegal;
          parent = found->second.abstractState;
        }
        setLegality(name, illegal);
      }
    } else {
      const auto &group = session.stateGroups.at(key);
      for (const auto &[name, state] : group.states) {
        bool illegal = state.getIllegal();
        for (auto parent = state.getAbstractState(); parent && !illegal;) {
          auto abstract = group.states.at(parent.str());
          illegal |= abstract.getIllegal();
          parent = abstract.getAbstractState();
        }
        setLegality(name, illegal);
      }
    }
    auto listOfStates = [&](const std::optional<std::vector<std::string>> &names) {
      SmallVector<Attribute> result;
      if (names && names->empty())
        for (const auto &name : legal)
          result.push_back(builder.getStringAttr(name));
      else if (names)
        for (const auto &name : *names)
          result.push_back(builder.getStringAttr(name));
      return builder.getArrayAttr(result);
    };
    SmallVector<Attribute> transitions;
    for (const auto &[name, row] : catalog.transitions) {
      SmallVector<Attribute> pairs;
      for (const auto &[from, to] : row.paired)
        pairs.push_back(builder.getArrayAttr(
            {builder.getStringAttr(from), builder.getStringAttr(to)}));
      transitions.push_back(upf::StateTransitionAttr::get(
          module.getContext(), builder.getStringAttr(name),
          listOfStates(row.from), listOfStates(row.to),
          builder.getArrayAttr(pairs), row.illegal));
    }
    upf::UPFStateTransitionsOp::create(
        builder, catalog.location, key,
        builder.getArrayAttr(transitions), catalog.complete);
  }
  for (const auto &variation : session.supplyVariations)
    for (const auto &supply : variation.supplies)
      upf::UPFSupplyVariationOp::create(
          builder, variation.location, supplySymbol(rootFor(supply)),
          builder.getF64FloatAttr(variation.low),
          builder.getF64FloatAttr(variation.high));
  for (const auto &correlation : session.supplyCorrelations) {
    SmallVector<Attribute> members;
    for (const auto &supply : correlation.supplies)
      members.push_back(supplySymbol(rootFor(supply)));
    upf::UPFSupplyCorrelationOp::create(builder, correlation.location,
                                        builder.getArrayAttr(members));
  }
  if (failed(normalizeUPFSupplyEquivalences(module)))
    return failure();
  if (failed(resolveUPFDomainExtents(module)))
    return failure();
  if (failed(normalizeUPFPortDesignAttributes(module)) ||
      failed(validateUPFDesignAttributeBehavior(module)))
    return failure();
  if (failed(verify(module)))
    return failure();
  return session.savedIntent.write(session.queries);
#endif
}
} // namespace talos
