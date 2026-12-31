//===- PrepareNetGroups.cpp - Nets that ports connect ---------------------===//

#include "PrepareNetGroups.h"

#include "Detail.h"
#include "PrepareNetTopology.h"
#include "PrepareTopology.h"
#include "talos/Runtime/SDFTable.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/StringSwitch.h"

using namespace mlir;

namespace talos::simlowering {

/// What a system task or function needs from the nets of its arguments.
enum class CallUse {
  /// Their values.
  Values,
  /// The nets themselves.
  Arguments,
  /// Unknown tasks can also inspect the hierarchy.
  Design
};

static CallUse classifySystemCall(semantic::SVCallExpressionOp call) {
  StringRef name = call.getCalleeName();
  // IEEE 1800-2023 21.3.3: the format can be computed, and can contain %v.
  if (name == "$sformat" || name == "$sformatf") {
    SmallVector<Operation *> arguments = getChildren(call);
    unsigned format = name == "$sformat" ? 1 : 0;
    return format < arguments.size() &&
                   isa<semantic::SVStringLiteralOp>(arguments[format])
               ? CallUse::Values
               : CallUse::Arguments;
  }
  return llvm::StringSwitch<CallUse>(name)
      .Cases({"$bits", "$clog2", "$high", "$low", "$left", "$right", "$size",
              "$signed", "$unsigned", "$isunknown", "$onehot", "$onehot0",
              "$countones", "$past", "$stable", "$rose", "$fell"},
             CallUse::Values)
      .Cases({"$display", "$write", "$fdisplay", "$fwrite", "$fatal", "$error",
              "$warning", "$info"},
             CallUse::Values)
      .Cases({"$time", "$stime", "$realtime", "$timeformat", "$finish", "$stop",
              "$fopen", "$fclose", "$feof", "$fflush", "$fscanf", "$sscanf",
              "$readmemh", "$readmemb", "$urandom", "$system", "$test$plusargs",
              "$value$plusargs"},
             CallUse::Values)
      .Cases({"$countdrivers", "$monitor", "$strobe", "$fmonitor", "$fstrobe",
              "$swrite"},
             CallUse::Arguments)
      .Default(CallUse::Design);
}

/// IEEE 1800-2023 21.2.1.4: %v displays the resolved strength of a net.
static bool hasStrengthFormat(StringRef format) {
  for (size_t pos; (pos = format.find('%')) != StringRef::npos;) {
    format = format.drop_front(pos + 1);
    if (!format.consume_front("%") &&
        format.ltrim("-+0123456789. ").starts_with_insensitive("v"))
      return true;
  }
  return false;
}

void NetGroups::visitCall(semantic::SVCallExpressionOp call) {
  StringRef name = call.getCalleeName();
  if (!call.getIsSystemCall() || !name.starts_with("$"))
    return;
  if (name == "$sdf_annotate") {
    // The importer marks the ports a call can delay only if it could read
    // the file (32.4.4). A run-time call has a row even for an unknown file.
    annotatesTiming = true;
    if (auto runtime = call.getSdfRuntimeAttr()) {
      auto row = runtime.getAs<IntegerAttr>("call");
      if (!sdfTable || !row || row.getUInt() >= sdfTable->calls.size() ||
          !sdfTable->calls[row.getUInt()].knownFile)
        requireAll(Need::Separate);
    } else if (!call->hasAttr("talos.sdf_compile_time_applied")) {
      requireAll(Need::Separate);
    }
    return;
  }
  switch (classifySystemCall(call)) {
  case CallUse::Values:
    return;
  case CallUse::Arguments:
    return require(call, Need::Net);
  case CallUse::Design:
    return requireAll(Need::Net);
  }
}

void NetGroups::visitFormat(semantic::SVStringLiteralOp literal) {
  if (!hasStrengthFormat(literal.getConstantValue()))
    return;
  Operation *user = literal->getParentOp();
  while (isa_and_present<semantic::SVConversionExpressionOp>(user))
    user = user->getParentOp();
  auto call = dyn_cast_or_null<semantic::SVCallExpressionOp>(user);
  if (call && call.getIsSystemCall() && call.getCalleeName().starts_with("$"))
    return require(call, Need::Net);
  // The string can become the format of any call.
  requireAll(Need::Net);
}

void NetGroups::visitMember(Operation *op, TypeAttr receiver,
                            StringAttr member) {
  if (!valuePorts || designNeed >= Need::Net)
    return;
  if (!receiver)
    return requireAll(Need::Net);
  auto handle = dyn_cast<semantic::VirtualInterfaceType>(receiver.getValue());
  // The children of an expanded modport expression name its items (25.5.4).
  if (!handle || isModportAccess(op))
    return;
  // A read or an event expression can select any instance of the interface
  // (25.9). The symbol in the expression can belong to the type instance.
  auto ref = op->getAttrOfType<SymbolRefAttr>("referenced_symbol");
  Operation *symbol = ref ? symbols.lookup(ref.getLeafReference()) : nullptr;
  if (isa_and_nonnull<semantic::SVVariableSymbolOp>(symbol))
    return;
  if (!member || !isa_and_nonnull<semantic::SVNetSymbolOp>(symbol))
    return requireAll(Need::Net);
  auto body = symbol->getParentOfType<semantic::SVInstanceBodySymbolOp>();
  if (!body ||
      body->getAttr("virtual_interface_identity") !=
          handle.getInterfaceName() ||
      member.getValue() != getInstanceMemberPath(symbol))
    return requireAll(Need::Net);
  virtualNets[{handle.getInterfaceName(), member.getValue()}] = false;
}

void NetGroups::visit(Operation *op) {
  if (isa<semantic::SVPrimitiveInstanceSymbolOp>(op)) {
    if (isPassSwitch(op))
      require(op, Need::Separate);
    else if (valuePorts)
      require(op, Need::Net);
    return;
  }
  if (auto call = dyn_cast<semantic::SVCallExpressionOp>(op))
    return visitCall(call);
  if (isa<semantic::SVPortConnectionOp>(op) && op->hasAttr("sdf_interconnect"))
    return require(op, Need::Separate);
  if (isa<semantic::SVTimingPathSymbolOp,
          semantic::SVSystemTimingCheckSymbolOp>(op))
    return require(op, Need::Net);
  if (isa<semantic::SVNetAliasSymbolOp>(op))
    return require(op, Need::Net);
  if (!valuePorts)
    return;

  if (auto literal = dyn_cast<semantic::SVStringLiteralOp>(op))
    return visitFormat(literal);
  if (auto net = dyn_cast<semantic::SVNetSymbolOp>(op)) {
    if (net.getNetKind() != semantic::SVNetKind::Wire || net.getDelayFs() ||
        net.getUnsupportedDelay() || getRuntimeNetDelay(net) ||
        net.getDriveStrength0() || net.getDriveStrength1())
      require(op, Need::Net);
    return;
  }
  if (auto assign = dyn_cast<semantic::SVContinuousAssignSymbolOp>(op)) {
    if (assign.getDriveStrength0() || assign.getDriveStrength1())
      require(op, Need::Net);
    return;
  }
  if (auto port = dyn_cast<semantic::SVPortConnectionOp>(op)) {
    if (!port.getIsNet() || isCompileTimeOnlyInstanceMember(port))
      return;
    // A port driven from inside its instance can drive its parent and
    // siblings too. Preserve the connected network in that case.
    if (port.getDriveStrength0() || port.getDriveStrength1() ||
        (port.getDirection() != semantic::SVArgumentDirection::Out &&
         (port.getDirection() != semantic::SVArgumentDirection::In ||
          !port->hasAttr("driven_only_by_input_port"))))
      require(op, Need::Net);
    return;
  }
  if (isa<semantic::SVProceduralAssignStatementOp,
          semantic::SVProceduralDeassignStatementOp>(op))
    require(op, Need::Net);
}

unsigned NetGroups::getNode(StringRef path) {
  auto [entry, inserted] = nodes.try_emplace(path, nodes.size());
  if (inserted)
    classes.grow(nodes.size());
  return entry->second;
}

bool NetGroups::collectReference(StringRef path, Operation *reference,
                                 SmallVectorImpl<unsigned> &result) {
  auto symbolRef = reference->getAttrOfType<SymbolRefAttr>("referenced_symbol");
  Operation *symbol =
      symbolRef ? symbols.lookup(symbolRef.getLeafReference()) : nullptr;
  if (auto port = dyn_cast_or_null<semantic::SVModportPortSymbolOp>(symbol)) {
    // IEEE 1800-2023 25.5.4: the port denotes an expression of the interface.
    // Without one it denotes the item of the interface with its name.
    if (Operation *expression = getSingleRegionRoot(port.getBody()))
      return collectNames(expression, result);
    Operation *modport = port->getParentOp();
    StringRef base =
        modport ? getHierarchyName(modport->getParentOp()) : StringRef{};
    StringRef name = getDebugName(port);
    if (base.empty() || name.empty())
      return false;
    result.push_back(getNode((base + Twine(".") + name).str()));
    return true;
  }
  if (path.empty() || !symbol)
    return false;
  if (!isa<semantic::SVNetSymbolOp>(symbol))
    return true;
  unsigned node = getNode(path);
  if (StringRef name = getHierarchyName(symbol); name != path)
    classes.join(node, getNode(name));
  result.push_back(node);
  return true;
}

bool NetGroups::collectNames(Operation *root,
                             SmallVectorImpl<unsigned> &result) {
  bool known = true;
  root->walk([&](Operation *op) {
    if (auto named = dyn_cast<semantic::SVNamedValueExpressionOp>(op)) {
      known &= collectReference(named.getReferencedPath(), op, result);
    } else if (auto hierarchical =
                   dyn_cast<semantic::SVHierarchicalValueExpressionOp>(op)) {
      known &= collectReference(hierarchical.getReferencedPath(), op, result);
    } else if (isa<semantic::SVArbitrarySymbolExpressionOp>(op)) {
      known = false;
    } else if (isa<semantic::SVMemberAccessExpressionOp>(op)) {
      // A virtual interface selects a net when the access runs (25.9).
      SmallVector<Operation *> receiver = getChildren(op);
      auto type =
          receiver.empty()
              ? TypeAttr{}
              : receiver.front()->getAttrOfType<TypeAttr>("semantic_type");
      known &= type && !isa<semantic::VirtualInterfaceType>(type.getValue());
    }
  });
  return known;
}

void NetGroups::collectConnected(Operation *expression,
                                 SmallVectorImpl<unsigned> &result) {
  // A port connected to a computed value is a continuous assignment, which has
  // a strength of its own (10.3.4, 23.3.3).
  if (!expression ||
      isa<semantic::SVUnaryExpressionOp, semantic::SVBinaryExpressionOp,
          semantic::SVConditionalExpressionOp, semantic::SVInsideExpressionOp,
          semantic::SVCallExpressionOp>(expression))
    return;
  if (isa<semantic::SVNamedValueExpressionOp,
          semantic::SVHierarchicalValueExpressionOp>(expression)) {
    // An object that is not known joins as the name that it has.
    if (!collectNames(expression, result))
      if (auto path = expression->getAttrOfType<StringAttr>("referenced_path"))
        result.push_back(getNode(path));
    return;
  }
  SmallVector<Operation *> children = getChildren(expression);
  // The other operands of a select are values.
  if (isa<semantic::SVElementSelectExpressionOp,
          semantic::SVRangeSelectExpressionOp,
          semantic::SVMemberAccessExpressionOp>(expression) &&
      !children.empty())
    return collectConnected(children.front(), result);
  for (Operation *child : children)
    collectConnected(child, result);
}

void NetGroups::collectConnection(semantic::SVPortConnectionOp connection,
                                  SmallVectorImpl<unsigned> &result) {
  if (StringRef path = connection.getInternalPath().value_or(StringRef{});
      !path.empty())
    result.push_back(getNode(path));
  collectConnected(getSingleRegionRoot(connection.getInternal()), result);
  collectConnected(getSingleRegionRoot(connection.getActual()), result);
}

bool NetGroups::collectUse(Operation *op, SmallVectorImpl<unsigned> &result) {
  if (isa<semantic::SVNetSymbolOp>(op)) {
    result.push_back(getNode(getHierarchyName(op)));
    return true;
  }
  if (auto connection = dyn_cast<semantic::SVPortConnectionOp>(op)) {
    collectConnection(connection, result);
    return true;
  }
  if (isa<semantic::SVContinuousAssignSymbolOp,
          semantic::SVProceduralAssignStatementOp>(op)) {
    // The strength of an assignment (10.3.4) and a force (10.6.2) act on the
    // destination. The source is a value.
    bool known = false;
    for (Operation *child : getChildren(op))
      if (isa<semantic::SVAssignmentExpressionOp>(child))
        if (SmallVector<Operation *> sides = getChildren(child); !sides.empty())
          known = collectNames(sides.front(), result);
    return known;
  }
  if (isa<semantic::SVPrimitiveInstanceSymbolOp>(op)) {
    // A gate drives its outputs with a strength and reads values
    // (28.3.2, 28.4). A switch also passes on the strength of its input, but
    // not of its control (28.7, 28.8). The import makes an assignment of each
    // output.
    SmallVector<Operation *> terminals = getChildren(op);
    llvm::erase_if(terminals, [](Operation *terminal) {
      return isa<semantic::SVDelayControlOp, semantic::SVDelay3ControlOp>(
          terminal);
    });
    bool isSwitch = isPassSwitch(op) || isMosSwitch(op);
    bool hasOutput = llvm::any_of(terminals, [](Operation *terminal) {
      return isa<semantic::SVAssignmentExpressionOp>(terminal);
    });
    bool known = true;
    for (auto [index, terminal] : llvm::enumerate(terminals))
      if (!hasOutput || isa<semantic::SVAssignmentExpressionOp>(terminal) ||
          (isSwitch && index < 2))
        known &= collectNames(terminal, result);
    return known;
  }
  bool known = collectNames(op, result);
  if (isa<semantic::SVTimingPathSymbolOp>(op)) {
    if (auto inputs = op->getAttrOfType<ArrayAttr>("timing_input_paths"))
      for (auto input : inputs.getAsRange<StringAttr>())
        result.push_back(getNode(input));
    if (auto output = op->getAttrOfType<StringAttr>("timing_output_path"))
      result.push_back(getNode(output));
  }
  return known;
}

void NetGroups::build(ArrayRef<semantic::SVPortConnectionOp> connections,
                      const llvm::StringMap<std::string> &aliases,
                      const llvm::StringMap<semantic::SVNetSymbolOp> &nets) {
  // All targets of a virtual member must use the same kind of descriptor.
  if (!virtualNets.empty() && designNeed < Need::Net) {
    for (const auto &entry : nets) {
      auto body = getInterfaceMemberOwner(entry.second);
      if (!body)
        continue;
      auto found =
          virtualNets.find({body->getAttr("virtual_interface_identity"),
                            getInstanceMemberPath(entry.second)});
      if (found != virtualNets.end()) {
        found->second = true;
        require(entry.second, Need::Net);
      }
    }
    if (llvm::any_of(virtualNets, [](auto &entry) { return !entry.second; }))
      requireAll(Need::Net);
  }
  // A call of $sdf_annotate can come after the paths that it changes.
  if (annotatesTiming)
    for (Use &use : uses)
      if (isa<semantic::SVTimingPathSymbolOp,
              semantic::SVSystemTimingCheckSymbolOp>(use.op))
        use.need = Need::Separate;
  // Most designs use values alone, and some have a use that affects all nets.
  const Need least = valuePorts ? designNeed : std::max(designNeed, Need::Net);
  // An alias joins the physical nets of its operands, even for a single bit
  // (10.11). A switch can reach a port through it even with value ports off.
  llvm::erase_if(uses, [&](const Use &use) {
    return use.need <= least && !isa<semantic::SVNetAliasSymbolOp>(use.op);
  });
  if (uses.empty())
    return;

  SmallVector<unsigned> group;
  for (semantic::SVPortConnectionOp connection : connections) {
    group.clear();
    collectConnection(connection, group);
    for (unsigned node : group)
      classes.join(group.front(), node);
  }
  for (const auto &alias : aliases) {
    unsigned name = getNode(alias.getKey());
    unsigned object = getNode(alias.second);
    classes.join(name, object);
  }

  SmallVector<std::pair<unsigned, Need>> marks;
  for (const Use &use : uses) {
    group.clear();
    bool alias = isa<semantic::SVNetAliasSymbolOp>(use.op);
    if (!collectUse(use.op, group))
      requireAll(alias ? Need::Separate : use.need);
    if (alias)
      for (unsigned node : group)
        classes.join(group.front(), node);
    for (unsigned node : group)
      marks.emplace_back(node, use.need);
  }
  classes.compress();
  classNeeds.assign(classes.getNumClasses(), Need::Value);
  for (auto [node, need] : marks)
    classNeeds[classes[node]] = std::max(classNeeds[classes[node]], need);
}

NetGroups::Need NetGroups::getNeed(StringRef path) const {
  if (uses.empty())
    return designNeed;
  auto node = nodes.find(path);
  // Every port has a node. Of any other object nothing is known.
  if (node == nodes.end())
    return Need::Separate;
  return std::max(designNeed, classNeeds[classes[node->second]]);
}

} // namespace talos::simlowering
