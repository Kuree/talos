//===- PrepareContainerPorts.cpp - Ports that share an array --------------===//
//
// A port of a queue, a dynamic array or an associative array is a continuous
// assignment (IEEE 1800-2023 23.3.3.2), which copies the whole array after
// each change. This file finds the ports that can be the variable they connect
// to instead, as ref ports are.
//
// 4.7 lets the simulator suspend a process after any statement and run the
// active events in any order, so an assignment that follows each change at once
// is one of the legal executions. It differs from the copy only for a process
// that writes one of the two and reads the other without letting the
// assignment run, for a value from before the assignment, and where 4.5 orders
// the assignment after another region. ContainerPorts::canShare has the list of
// conditions. Each of them is proved from every mention of the two variables;
// a mention that is not understood keeps the copy.
//
//===----------------------------------------------------------------------===//

#include "PrepareTopology.h"

#include "DesignDescriptorMaterializer.h"
#include "Detail.h"
#include "talos/Dialect/UPF/UPFOps.h"

#include "mlir/IR/AttrTypeSubElements.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/StringSwitch.h"

using namespace mlir;

namespace talos::simlowering {
namespace {

bool containsContainer(Type type) {
  AttrTypeWalker walker;
  walker.addWalk([](Type nested) {
    if (isa<semantic::ClassHandleType>(nested))
      return WalkResult::skip();
    return isa<semantic::QueueType, semantic::DynArrayType,
               semantic::AssocArrayType>(nested)
               ? WalkResult::interrupt()
               : WalkResult::advance();
  });
  return walker.walk(type).wasInterrupted();
}

/// The instance body that directly holds `op`, through generate blocks and
/// arrays of instances only.
semantic::SVInstanceBodySymbolOp getDeclaringBody(Operation *op) {
  Operation *parent = op->getParentOp();
  while (isa_and_nonnull<semantic::SVGenerateBlockSymbolOp,
                         semantic::SVGenerateBlockArraySymbolOp,
                         semantic::SVInstanceArraySymbolOp>(parent))
    parent = parent->getParentOp();
  return dyn_cast_or_null<semantic::SVInstanceBodySymbolOp>(parent);
}

bool isSymbolOrType(Operation *op) {
  StringRef name = op->getName().getStringRef();
  return name.starts_with("talos.sv.symbol.") ||
         name.starts_with("talos.sv.type.");
}

/// What the design does with one variable or port.
struct Uses {
  /// A mention that is not understood, or that a condition excludes: it is
  /// outside of the module that declares the variable, or in a construct that
  /// samples, forces or initializes.
  bool unknown = false;
  /// A subroutine of the module mentions it.
  bool inSubroutine = false;
  unsigned writes = 0;
  /// Something writes it in the Reactive region.
  bool reactiveWrite = false;
  /// A task holds a reference to it or to a part of it.
  bool heldReference = false;
  /// Something reads its sampled value.
  bool sampled = false;
};

/// What the design does with the subroutines and processes of one module.
struct BodyFacts {
  /// A process of another module, an assertion or C code calls a subroutine.
  bool calledFromElsewhere = false;
  /// Processes of the module can continue in the Reactive region.
  bool reactiveProcesses = false;
};

struct Candidate {
  semantic::SVPortConnectionOp connection;
  std::string port;
  StaticStorageView actual;
  /// The declarations of the two.
  Operation *portSymbol;
  Operation *actualSymbol;

  bool isInput() const {
    return const_cast<semantic::SVPortConnectionOp &>(connection)
               .getDirection() == semantic::SVArgumentDirection::In;
  }
};

class ContainerPorts {
public:
  ContainerPorts(semantic::SVRootSymbolOp root,
                 const llvm::StringMap<Operation *> &symbols)
      : root(root), symbols(symbols) {}

  void run(PreparedPortAliases &result);

private:
  std::optional<Candidate> getCandidate(semantic::SVPortConnectionOp);
  bool isModule(semantic::SVInstanceBodySymbolOp body);
  void collectUses();
  void recordMention(Operation *mention, Uses &uses);
  void recordCall(semantic::SVCallExpressionOp call);
  bool canShare(const Candidate &candidate);
  StringRef getStorage(StringRef path);
  bool sharesPort(StringRef port);

  semantic::SVRootSymbolOp root;
  const llvm::StringMap<Operation *> &symbols;
  /// By the path of the port.
  llvm::StringMap<Candidate> candidates;
  llvm::StringMap<Uses> uses;
  llvm::DenseMap<Operation *, BodyFacts> bodies;
  /// The candidates by instance, to compare what its ports connect to.
  llvm::DenseMap<Operation *, SmallVector<StringRef>> portsByInstance;
  llvm::StringMap<bool> decisions;
};

bool ContainerPorts::isModule(semantic::SVInstanceBodySymbolOp body) {
  auto instance =
      body ? dyn_cast<semantic::SVInstanceSymbolOp>(body->getParentOp())
           : semantic::SVInstanceSymbolOp{};
  auto reference =
      instance ? instance->getAttrOfType<SymbolRefAttr>("referenced_symbol")
               : SymbolRefAttr{};
  auto definition = reference
                        ? dyn_cast_or_null<semantic::SVDefinitionSymbolOp>(
                              symbols.lookup(reference.getLeafReference()))
                        : semantic::SVDefinitionSymbolOp{};
  return definition &&
         definition.getDefinitionKind() == semantic::SVDefinitionKind::Module;
}

/// The connection of a whole variable of a module to a port of the same type
/// that contains a container.
std::optional<Candidate>
ContainerPorts::getCandidate(semantic::SVPortConnectionOp connection) {
  bool input = connection.getDirection() == semantic::SVArgumentDirection::In;
  if (!input &&
      (connection.getDirection() != semantic::SVArgumentDirection::Out ||
       connection.getIsNet()))
    return std::nullopt;
  Type type = connection.getFormalType();
  if (!containsContainer(type) || containsEventHandle(type))
    return std::nullopt;
  StringRef port = connection.getInternalPath().value_or(StringRef{});
  auto portReference =
      connection->getAttrOfType<SymbolRefAttr>("internal_symbol");
  auto actual = dyn_cast_or_null<semantic::SVNamedValueExpressionOp>(
      input ? getSingleRegionRoot(connection.getActual())
            : getPortActualLValue(connection));
  if (port.empty() || !portReference || !actual ||
      getSingleRegionRoot(connection.getInternal()) ||
      actual->getAttrOfType<TypeAttr>("semantic_type") != TypeAttr::get(type))
    return std::nullopt;
  FailureOr<StaticStorageView> view = getStaticStorageView(actual);
  Operation *portSymbol = symbols.lookup(portReference.getLeafReference());
  Operation *actualSymbol =
      symbols.lookup(actual.getReferencedSymbol().getLeafReference());
  if (failed(view) || !view->identity || !view->indices.empty() ||
      view->rootType != view->viewType || !portSymbol || !actualSymbol ||
      !isa<semantic::SVVariableSymbolOp, semantic::SVNetSymbolOp>(portSymbol) ||
      !isa<semantic::SVVariableSymbolOp, semantic::SVNetSymbolOp>(
          actualSymbol) ||
      portSymbol->getAttr("semantic_type") != TypeAttr::get(type))
    return std::nullopt;
  return Candidate{connection, port.str(), *view, portSymbol, actualSymbol};
}

/// Whether a builtin method only reads the array it is called on.
bool isReadingMethod(StringRef name) {
  return llvm::StringSwitch<bool>(name)
      .Cases({"size", "num", "exists", "first", "last", "next", "prev"}, true)
      .Cases({"find", "find_index", "find_first", "find_first_index"}, true)
      .Cases({"find_last", "find_last_index", "min", "max"}, true)
      .Cases({"unique", "unique_index", "sum", "product", "and"}, true)
      .Cases({"or", "xor", "map"}, true)
      .Default(false);
}

bool isReadingSystemCall(StringRef name) {
  return llvm::StringSwitch<bool>(name)
      .Cases({"$display", "$displayb", "$displayh", "$displayo"}, true)
      .Cases({"$write", "$writeb", "$writeh", "$writeo"}, true)
      .Cases({"$strobe", "$monitor", "$sformatf", "$typename"}, true)
      .Cases({"$fatal", "$error", "$warning", "$info"}, true)
      .Cases({"$size", "$bits", "$left", "$right", "$low", "$high"}, true)
      .Cases({"$increment", "$dimensions", "$unpacked_dimensions"}, true)
      .Cases({"$isunknown", "$countones", "$onehot", "$onehot0"}, true)
      .Cases({"$countbits", "$signed", "$unsigned", "$clog2"}, true)
      .Default(false);
}

bool isSamplingSystemCall(StringRef name) {
  return llvm::StringSwitch<bool>(name)
      .Cases({"$sampled", "$past", "$rose", "$fell"}, true)
      .Cases({"$stable", "$changed"}, true)
      .Default(false);
}

/// Classify one expression that names a candidate's variable.
void ContainerPorts::recordMention(Operation *mention, Uses &uses) {
  if (!isa<semantic::SVNamedValueExpressionOp>(mention)) {
    uses.unknown = true;
    return;
  }
  // Where the mention is. Each construct between it and the module must be one
  // whose region and time are known.
  semantic::SVInstanceBodySymbolOp owner;
  bool assertion = false, reactive = false, procedural = false;
  for (Operation *op = mention->getParentOp(); op; op = op->getParentOp()) {
    if (isa<semantic::SVProceduralAssignStatementOp,
            semantic::SVProceduralDeassignStatementOp>(op)) {
      uses.unknown = true;
      return;
    }
    if (isa<semantic::SVConcurrentAssertionStatementOp>(op))
      assertion = reactive = true;
    // An output port of a program is assigned to the variable in the Reactive
    // region (24.3.1), one of a module in the Active region.
    if (auto connection = dyn_cast<semantic::SVPortConnectionOp>(op)) {
      auto port = connection->getAttrOfType<SymbolRefAttr>("internal_symbol");
      Operation *symbol =
          port ? symbols.lookup(port.getLeafReference()) : nullptr;
      reactive |= !symbol || !isModule(getDeclaringBody(symbol));
    }
    if (auto immediate =
            dyn_cast<semantic::SVImmediateAssertionStatementOp>(op))
      reactive |= immediate.getIsDeferred();
    if (!isSymbolOrType(op))
      continue;
    if ((owner = dyn_cast<semantic::SVInstanceBodySymbolOp>(op)))
      break;
    if (isa<semantic::SVSubroutineSymbolOp>(op)) {
      uses.inSubroutine = true;
      if (!getDeclaringBody(op)) {
        uses.unknown = true;
        return;
      }
    }
    procedural |= isa<semantic::SVProceduralBlockSymbolOp,
                      semantic::SVSubroutineSymbolOp>(op);
    // The initial value of a static variable is from before the processes.
    if (auto variable = dyn_cast<semantic::SVVariableSymbolOp>(op);
        variable && isAutomaticLocalSymbol(variable))
      continue;
    if (!isa<semantic::SVProceduralBlockSymbolOp,
             semantic::SVContinuousAssignSymbolOp,
             semantic::SVSubroutineSymbolOp, semantic::SVStatementBlockSymbolOp,
             semantic::SVGenerateBlockSymbolOp,
             semantic::SVGenerateBlockArraySymbolOp,
             semantic::SVInstanceSymbolOp, semantic::SVInstanceArraySymbolOp>(
            op)) {
      uses.unknown = true;
      return;
    }
  }
  Operation *declaration =
      symbols.lookup(cast<semantic::SVNamedValueExpressionOp>(mention)
                         .getReferencedSymbol()
                         .getLeafReference());
  if (!owner || !declaration || getDeclaringBody(declaration) != owner) {
    uses.unknown = true;
    return;
  }
  uses.sampled |= assertion;
  auto recordWrite = [&] {
    ++uses.writes;
    uses.reactiveWrite |=
        reactive || (procedural && bodies[owner].reactiveProcesses);
  };

  // What the mention does: follow the selected part, or a list of parts, to
  // the operation that uses it.
  Operation *place = mention;
  for (;; place = place->getParentOp()) {
    Operation *user = place->getParentOp();
    if (auto connection = dyn_cast<semantic::SVPortConnectionOp>(user)) {
      // A ref or inout port has mentions of its own.
      if (connection.getDirection() != semantic::SVArgumentDirection::In)
        uses.unknown = true;
      return;
    }
    SmallVector<Operation *> children = getChildren(user);
    auto position = llvm::find(children, place);
    if (position == children.end()) {
      uses.unknown = true;
      return;
    }
    size_t index = position - children.begin();
    if (isa<semantic::SVElementSelectExpressionOp,
            semantic::SVRangeSelectExpressionOp,
            semantic::SVMemberAccessExpressionOp>(user)) {
      if (index != 0)
        return; // An index is only read.
      continue;
    }
    if (isa<semantic::SVConcatenationExpressionOp,
            semantic::SVStreamingConcatenationExpressionOp,
            semantic::SVConversionExpressionOp,
            semantic::SVSimpleAssignmentPatternExpressionOp>(user))
      continue;
    if (auto assignment = dyn_cast<semantic::SVAssignmentExpressionOp>(user)) {
      if (index == (assignment.getHasTimingControl() ? 1 : 0))
        recordWrite();
      return;
    }
    if (auto unary = dyn_cast<semantic::SVUnaryExpressionOp>(user)) {
      using Unary = semantic::SVUnaryOperator;
      if (llvm::is_contained({Unary::Preincrement, Unary::Predecrement,
                              Unary::Postincrement, Unary::Postdecrement},
                             unary.getOperatorKind()))
        recordWrite();
      return;
    }
    if (auto call = dyn_cast<semantic::SVCallExpressionOp>(user)) {
      StringRef name = call.getCalleeName();
      if (call.getIsSystemCall()) {
        uses.sampled |= isSamplingSystemCall(name);
        if (isReadingSystemCall(name) || isSamplingSystemCall(name))
          return;
        // The index argument of first() and the like is written.
        bool reads = isReadingMethod(name);
        if (reads &&
            llvm::is_contained({"first", "last", "next", "prev"}, name))
          if (auto type = place->getAttrOfType<TypeAttr>("semantic_type"))
            reads = isa<semantic::AssocArrayType>(type.getValue());
        if (!reads)
          recordWrite();
        return;
      }
      auto reference = call->getAttrOfType<SymbolRefAttr>("referenced_symbol");
      auto callee = reference
                        ? dyn_cast_or_null<semantic::SVSubroutineSymbolOp>(
                              symbols.lookup(reference.getLeafReference()))
                        : semantic::SVSubroutineSymbolOp{};
      SmallVector<semantic::SVFormalArgumentSymbolOp> formals;
      if (callee)
        for (Operation *child : getChildren(callee))
          if (auto formal = dyn_cast<semantic::SVFormalArgumentSymbolOp>(child))
            formals.push_back(formal);
      size_t receivers = children.size() - formals.size();
      if (!callee || formals.size() > children.size() || index < receivers) {
        uses.unknown = true;
        return;
      }
      semantic::SVFormalArgumentSymbolOp formal = formals[index - receivers];
      switch (formal.getDirection()) {
      case semantic::SVArgumentDirection::In:
        return;
      case semantic::SVArgumentDirection::Ref:
        uses.heldReference |=
            callee.getSubroutineKind() == semantic::SVSubroutineKind::Task;
        if (formal.getIsConst().value_or(false))
          return;
        [[fallthrough]];
      default:
        recordWrite();
        return;
      }
    }
    // Every other expression, statement, event control or assertion reads.
    // The rest, such as a constraint, is not known.
    StringRef name = user->getName().getStringRef();
    if (!name.starts_with("talos.sv.expression.") &&
        !name.starts_with("talos.sv.statement.") &&
        !name.starts_with("talos.sv.timing.") &&
        !name.starts_with("talos.sv.assertion.") &&
        !isa<semantic::SVContinuousAssignSymbolOp,
             semantic::SVVariableSymbolOp>(user))
      uses.unknown = true;
    return;
  }
}

void ContainerPorts::recordCall(semantic::SVCallExpressionOp call) {
  auto reference = call->getAttrOfType<SymbolRefAttr>("referenced_symbol");
  if (call.getIsSystemCall() || !reference)
    return;
  Operation *callee = symbols.lookup(reference.getLeafReference());
  auto body =
      callee ? getDeclaringBody(callee) : semantic::SVInstanceBodySymbolOp{};
  if (!body)
    return;
  bool local = true;
  Operation *op = call->getParentOp();
  for (; op && !isa<semantic::SVInstanceBodySymbolOp>(op);
       op = op->getParentOp()) {
    auto immediate = dyn_cast<semantic::SVImmediateAssertionStatementOp>(op);
    local &= !isa<semantic::SVConcurrentAssertionStatementOp>(op) &&
             !(immediate && immediate.getIsDeferred());
    if (isSymbolOrType(op))
      local &= isa<
          semantic::SVProceduralBlockSymbolOp,
          semantic::SVContinuousAssignSymbolOp, semantic::SVSubroutineSymbolOp,
          semantic::SVStatementBlockSymbolOp, semantic::SVGenerateBlockSymbolOp,
          semantic::SVGenerateBlockArraySymbolOp, semantic::SVVariableSymbolOp,
          semantic::SVInstanceSymbolOp, semantic::SVInstanceArraySymbolOp>(op);
  }
  if (!local || op != body)
    bodies[body].calledFromElsewhere = true;
}

void ContainerPorts::collectUses() {
  SmallVector<std::pair<Operation *, StringRef>> mentions;
  root->walk([&](Operation *op) {
    if (auto path = op->getAttrOfType<StringAttr>("referenced_path"))
      if (uses.contains(path.getValue()))
        mentions.emplace_back(op, path.getValue());
    if (auto call = dyn_cast<semantic::SVCallExpressionOp>(op))
      recordCall(call);
    if (auto subroutine = dyn_cast<semantic::SVSubroutineSymbolOp>(op);
        subroutine && subroutine.getDpiExportCIdentifierAttr())
      if (auto body = getDeclaringBody(op))
        bodies[body].calledFromElsewhere = true;
    // An expect statement and an event control on a sequence continue the
    // process after the Observed region (16.17, 9.4.2.4).
    bool continues =
        isa<semantic::SVAssertionInstanceExpressionOp>(op) &&
        !op->getParentOfType<semantic::SVConcurrentAssertionStatementOp>();
    if (auto statement =
            dyn_cast<semantic::SVConcurrentAssertionStatementOp>(op))
      continues =
          statement.getAssertionKind() == semantic::SVAssertionKind::Expect;
    if (continues)
      if (auto body = op->getParentOfType<semantic::SVInstanceBodySymbolOp>())
        bodies[body].reactiveProcesses = true;
  });
  for (auto [mention, path] : mentions)
    recordMention(mention, uses[path]);
}

/// The variable that `path` names if every candidate shares.
StringRef ContainerPorts::getStorage(StringRef path) {
  for (auto found = candidates.find(path); found != candidates.end();
       found = candidates.find(path))
    path = found->second.actual.path;
  return path;
}

/// The conditions under which a port is the variable it connects to.
bool ContainerPorts::canShare(const Candidate &candidate) {
  const Uses &port = uses[candidate.port];
  const Uses &actual = uses[candidate.actual.path];
  Operation *instance = candidate.connection->getParentOp();
  semantic::SVInstanceBodySymbolOp inside =
      getDeclaringBody(candidate.portSymbol);
  semantic::SVInstanceBodySymbolOp outside =
      getDeclaringBody(candidate.actualSymbol);

  // 1. Both are declared in a module, the variable in the one that has the
  // instance: a program is in another region set, a virtual interface can name
  // the port of any instance, and any process can name a package's variable.
  if (!isModule(inside) || !isModule(outside) ||
      getDeclaringBody(instance) != outside)
    return false;
  // 2. Each mention is understood, and in the module that declares the name.
  // No process then writes one and reads the other, as the processes of a
  // module mention only its own names. This excludes force, release, assign,
  // deassign, initial values of static variables, clocking blocks, coverage,
  // classes and hierarchical names.
  if (port.unknown || actual.unknown)
    return false;
  // 3. The same for the subroutines that mention them: no process of another
  // module, assertion or C code runs these.
  if ((port.inSubroutine && bodies[inside].calledFromElsewhere) ||
      (actual.inSubroutine && bodies[outside].calledFromElsewhere))
    return false;
  // 4. The source of the assignment is not written in the Reactive region,
  // which completes before the assignment runs (4.5). That includes a program
  // that writes it through a port. A continuous assignment or a port of a
  // module that passes such a value on runs in the Active region, where only
  // the processes of condition 2 can tell the two apart.
  const Uses &source = candidate.isInput() ? actual : port;
  const Uses &sink = candidate.isInput() ? port : actual;
  if (source.reactiveWrite)
    return false;
  // 5. The port is the only thing that writes the other side.
  if (sink.writes != (candidate.isInput() ? 0 : 1))
    return false;
  // 6. No task holds a reference to an element of the other side: each
  // assignment of the whole array would make it outdated (7.10.3, 13.5.2).
  if (sink.heldReference)
    return false;
  // 7. The other side has no value of its own before the first assignment: an
  // initial value, or one that a sampled value of time zero shows (16.5.1).
  if (!candidate.isInput() && (!getChildren(candidate.portSymbol).empty() ||
                               !getChildren(candidate.actualSymbol).empty()))
    return false;
  if (candidate.isInput()) {
    if (!getChildren(candidate.portSymbol).empty())
      return false;
    if (port.sampled) {
      Operation *storage = candidate.actualSymbol;
      for (auto next = candidates.find(candidate.actual.path);
           next != candidates.end();
           next = candidates.find(next->second.actual.path))
        storage = next->second.actualSymbol;
      if (!getChildren(storage).empty())
        return false;
    }
  }
  // 8. No other port of the instance writes the variable of an input port:
  // a process of the module can write the one and read the other.
  if (candidate.isInput())
    for (StringRef other : portsByInstance.lookup(instance))
      if (!candidates.find(other)->second.isInput() &&
          getStorage(other) == getStorage(candidate.port))
        return false;
  // 9. The variable has storage: it is no input port that is a net and has a
  // copy of its own.
  return isa<semantic::SVVariableSymbolOp>(candidate.actualSymbol) ||
         sharesPort(candidate.actual.path);
}

bool ContainerPorts::sharesPort(StringRef port) {
  auto found = candidates.find(port);
  if (found == candidates.end())
    return false;
  if (auto decided = decisions.find(port); decided != decisions.end())
    return decided->second;
  bool shares = canShare(found->second);
  decisions[port] = shares;
  return shares;
}

void ContainerPorts::run(PreparedPortAliases &result) {
  for (semantic::SVPortConnectionOp connection : result.connections)
    if (std::optional<Candidate> candidate = getCandidate(connection)) {
      uses.try_emplace(candidate->port);
      uses.try_emplace(candidate->actual.path);
      auto entry = candidates.try_emplace(candidate->port, *candidate).first;
      portsByInstance[connection->getParentOp()].push_back(entry->getKey());
    }
  if (candidates.empty())
    return;
  collectUses();
  // The connection stays in the inventory, which describes the port. As with a
  // ref port, no process carries it out.
  for (const auto &[port, candidate] : candidates)
    if (sharesPort(port)) {
      result.aliases[port] = candidate.actual.path;
      result.refViews[port] = candidate.actual;
    }
}

} // namespace

void shareContainerPorts(semantic::SVRootSymbolOp root,
                         const llvm::StringMap<Operation *> &symbols,
                         PreparedPortAliases &result) {
  // A power domain can sit on any connection (IEEE 1801-2018 9.8).
  auto module = root->getParentOfType<ModuleOp>();
  if (module && !module.getOps<upf::UPFDomainOp>().empty())
    return;
  ContainerPorts(root, symbols).run(result);
}

} // namespace talos::simlowering
