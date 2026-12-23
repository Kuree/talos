//===- FrontendPorts.cpp - Importer port connections ----------------------===//
//
// Port connections: their provenance, the connection operations of an instance,
// and ports coerced to inout.
//
//===----------------------------------------------------------------------===//

#include "SlangASTImporter.h"

using namespace mlir;

namespace talos::frontend {

slangir::PortConnectionKind SlangASTImporter::getConnectionProvenance(
    const slang::ast::InstanceSymbol &instance,
    const slang::ast::PortConnection &connection,
    const slang::ast::Symbol &externalPort, size_t resolvedOrdinal) {
  using Kind = slangir::PortConnectionKind;
  if (connection.isWildcard)
    return Kind::Wildcard;
  if (connection.isImplicit)
    return Kind::Implicit;

  const slang::syntax::SyntaxNode *syntax = instance.getSyntax();
  if (!syntax ||
      syntax->kind != slang::syntax::SyntaxKind::HierarchicalInstance)
    return connection.getExpression() ? Kind::Ordered : Kind::Omitted;
  const auto &connections =
      syntax->as<slang::syntax::HierarchicalInstanceSyntax>().connections;
  bool named = false;
  for (const slang::syntax::PortConnectionSyntax *candidate : connections) {
    if (candidate->kind == slang::syntax::SyntaxKind::NamedPortConnection ||
        candidate->kind == slang::syntax::SyntaxKind::WildcardPortConnection) {
      named = true;
      break;
    }
  }

  bool hasDefault = false;
  if (externalPort.kind == slang::ast::SymbolKind::Port) {
    const auto &port = externalPort.as<slang::ast::PortSymbol>();
    hasDefault = port.direction == slang::ast::ArgumentDirection::In &&
                 port.hasInitializer() &&
                 connection.getExpression() == port.getInitializer();
  }
  if (!named) {
    if (resolvedOrdinal >= connections.size())
      return hasDefault ? Kind::Default : Kind::Omitted;
    return connections[resolvedOrdinal]->kind ==
                   slang::syntax::SyntaxKind::EmptyPortConnection
               ? Kind::ExplicitOpen
               : Kind::Ordered;
  }

  for (const slang::syntax::PortConnectionSyntax *candidate : connections) {
    if (candidate->kind != slang::syntax::SyntaxKind::NamedPortConnection)
      continue;
    const auto &namedConnection =
        candidate->as<slang::syntax::NamedPortConnectionSyntax>();
    if (namedConnection.name.valueText() != externalPort.name)
      continue;
    if (!namedConnection.openParen)
      return Kind::Implicit;
    return namedConnection.expr ? Kind::Named : Kind::ExplicitOpen;
  }
  for (const slang::syntax::PortConnectionSyntax *candidate : connections)
    if (candidate->kind == slang::syntax::SyntaxKind::WildcardPortConnection &&
        connection.getExpression())
      return Kind::Wildcard;
  return hasDefault ? Kind::Default : Kind::Omitted;
}

void SlangASTImporter::importPortConnections(
    const slang::ast::InstanceSymbol &instance) {
  std::span<const slang::ast::PortConnection *const> connections =
      instance.getPortConnections();
  std::span<const slang::ast::Symbol *const> externalPorts =
      instance.body.getPortList();

  // The formal list preserves header order. In non-ANSI declarations the
  // port symbol can point at the inner reference or body declarator.
  const slang::syntax::PortListSyntax *formalList = nullptr;
  if (const auto *syntax = instance.body.getDefinition().getSyntax())
    if (const auto *declaration =
            syntax->as_if<slang::syntax::ModuleDeclarationSyntax>())
      formalList = declaration->header->ports;
  auto hasExplicitName = [&](size_t ordinal) {
    if (!formalList)
      return false;
    using namespace slang::syntax;
    if (const auto *ansi = formalList->as_if<AnsiPortListSyntax>())
      return ordinal < ansi->ports.size() &&
             ansi->ports[ordinal]->kind == SyntaxKind::ExplicitAnsiPort;
    if (const auto *nonAnsi = formalList->as_if<NonAnsiPortListSyntax>())
      return ordinal < nonAnsi->ports.size() &&
             nonAnsi->ports[ordinal]->kind == SyntaxKind::ExplicitNonAnsiPort;
    return false;
  };

  llvm::DenseMap<const slang::ast::PortSymbol *, const slang::ast::Symbol *>
      leafToExternal;
  llvm::DenseMap<const slang::ast::Symbol *, size_t> externalOrdinals;
  for (auto [externalOrdinal, port] : llvm::enumerate(externalPorts)) {
    externalOrdinals[port] = externalOrdinal;
    if (port->kind == slang::ast::SymbolKind::Port)
      leafToExternal[&port->as<slang::ast::PortSymbol>()] = port;
    else if (port->kind == slang::ast::SymbolKind::MultiPort)
      for (const slang::ast::PortSymbol *leaf :
           port->as<slang::ast::MultiPortSymbol>().ports)
        leafToExternal[leaf] = port;
  }

  for (auto [ordinal, connection] : llvm::enumerate(connections)) {
    const slang::ast::Symbol &formal = connection->port;
    const slang::ast::Symbol *external = &formal;
    if (formal.kind == slang::ast::SymbolKind::Port)
      if (auto found =
              leafToExternal.find(&formal.as<slang::ast::PortSymbol>());
          found != leafToExternal.end())
        external = found->second;

    slang::ast::ArgumentDirection direction =
        slang::ast::ArgumentDirection::InOut;
    Type formalType = slangir::UntypedType::get(builder.getContext());
    bool isNet = false;
    bool isAnsi = false;
    bool drivenOnlyByInput = false;
    const slang::ast::Expression *internal = nullptr;
    if (formal.kind == slang::ast::SymbolKind::Port) {
      const auto &port = formal.as<slang::ast::PortSymbol>();
      direction = port.direction;
      formalType = typeConverter.convert(port.getType());
      isNet = port.isNetPort();
      isAnsi = port.isAnsiPort;
      internal = port.getInternalExpr();
      if (isNet && direction != slang::ast::ArgumentDirection::InOut &&
          isPortCoercedToInOut(instance, *connection, port, drivenOnlyByInput))
        direction = slang::ast::ArgumentDirection::InOut;
    }

    NamedAttrList attrs;
    attrs.set("node_id", builder.getI64IntegerAttr(nextNodeId++));
    SmallVector<Attribute> vpiAttributes;
    appendVPIAttributes(compilation.getAttributes(*connection), vpiAttributes);
    appendVPIAttributes(compilation.getAttributes(formal), vpiAttributes,
                        /*onDefinition=*/true);
    if (!vpiAttributes.empty())
      attrs.set("hdl_vpi_attributes", builder.getArrayAttr(vpiAttributes));
    attrs.set("formal_path", builder.getStringAttr(getSymbolPath(formal)));
    attrs.set("formal_ordinal", builder.getI64IntegerAttr(ordinal));
    if (!formal.name.empty())
      attrs.set("formal_name", builder.getStringAttr(formal.name));
    attrs.set("direction", slangir::ArgumentDirectionAttr::get(
                               builder.getContext(), convertEnum(direction)));
    attrs.set("formal_type", TypeAttr::get(formalType));
    if (formal.kind == slang::ast::SymbolKind::Port) {
      const auto &port = formal.as<slang::ast::PortSymbol>();
      if (ArrayAttr layers = getVPITypedefLayers(port.getType()))
        attrs.set("vpi_typedef_layers", layers);
      // IEEE 1800-2023 32.4.4: an annotated load port keeps its own net, so
      // the connection must stay a delayed driver instead of collapsing.
      if (port.internalSymbol &&
          sdfAnnotations.getInterconnectAnnotations(*port.internalSymbol))
        attrs.set("sdf_interconnect", builder.getUnitAttr());
    }
    attrs.set("is_net", builder.getBoolAttr(isNet));
    if (drivenOnlyByInput)
      attrs.set("driven_only_by_input_port", builder.getUnitAttr());
    attrs.set("is_ansi", builder.getBoolAttr(isAnsi));
    bool actualIsConstant = false;
    if (const slang::ast::Expression *actual = connection->getExpression()) {
      // Ask Slang's evaluator instead of inferring constness from the
      // imported expression shape. In particular, a call can read design
      // state through its callee even when the actual has no named-value
      // node of its own.
      slang::ast::EvalContext evalContext(instance);
      actualIsConstant = static_cast<bool>(actual->eval(evalContext));
    }
    if (direction == slang::ast::ArgumentDirection::In &&
        !connection->getExpression()) {
      switch (instance.body.getDefinition().unconnectedDrive) {
      case slang::ast::UnconnectedDrive::Pull0:
        attrs.set("unconnected_drive_value", builder.getBoolAttr(false));
        actualIsConstant = true;
        break;
      case slang::ast::UnconnectedDrive::Pull1:
        attrs.set("unconnected_drive_value", builder.getBoolAttr(true));
        actualIsConstant = true;
        break;
      case slang::ast::UnconnectedDrive::None:
        break;
      }
    }
    attrs.set("actual_is_constant", builder.getBoolAttr(actualIsConstant));
    if (hasExplicitName(externalOrdinals.lookup(external)))
      attrs.set("formal_explicit_name", builder.getUnitAttr());
    attrs.set("provenance",
              slangir::PortConnectionKindAttr::get(
                  builder.getContext(),
                  getConnectionProvenance(instance, *connection, *external,
                                          externalOrdinals.lookup(external))));

    currentPendingReferences.clear();
    setSymbolReference(attrs, formal, builder.getStringAttr("formal_symbol"),
                       builder.getStringAttr("formal_path"));
    if (formal.kind == slang::ast::SymbolKind::Port) {
      const auto &port = formal.as<slang::ast::PortSymbol>();
      if (port.internalSymbol)
        setSymbolReference(attrs, *port.internalSymbol,
                           builder.getStringAttr("internal_symbol"),
                           builder.getStringAttr("internal_path"));
    }
    auto [interfaceInstance, modport] = connection->getIfaceConn();
    // For an interface array Slang's convenience connection points at a
    // synthetic element-shaped symbol. The resolved arbitrary-symbol
    // expression retains the actual array instance and its full hierarchy.
    if (const slang::ast::Expression *actual = connection->getExpression())
      if (const auto *arbitrary =
              actual->as_if<slang::ast::ArbitrarySymbolExpression>())
        interfaceInstance = arbitrary->symbol;
    if (interfaceInstance) {
      setSymbolReference(attrs, *interfaceInstance,
                         builder.getStringAttr("interface_instance_symbol"),
                         builder.getStringAttr("interface_instance_path"));
    }
    if (modport)
      attrs.set("selected_modport", builder.getStringAttr(modport->name));
    if (formal.kind == slang::ast::SymbolKind::InterfacePort) {
      const auto &port = formal.as<slang::ast::InterfacePortSymbol>();
      if (auto shape = port.getDeclaredRange()) {
        SmallVector<int64_t> bounds;
        for (const slang::ConstantRange &range : *shape) {
          bounds.push_back(range.left);
          bounds.push_back(range.right);
        }
        attrs.set("interface_shape", builder.getDenseI64ArrayAttr(bounds));
      }
    }

    Location location = sourceLocation(instance.location);
    auto record = slangir::PortConnectionOp::create(
        builder, location, TypeRange{}, ValueRange{}, attrs.getAttrs());
    record.getInternal().emplaceBlock();
    record.getActual().emplaceBlock();
    for (const PendingReferenceSeed &pending : currentPendingReferences)
      pendingReferences.push_back(
          {record, pending.target, pending.attributeName, pending.dimension});

    if (internal) {
      OpBuilder::InsertionGuard guard(builder);
      builder.setInsertionPointToStart(&record.getInternal().front());
      internal->visit(*this);
    }
    if (const slang::ast::Expression *actual = connection->getExpression()) {
      OpBuilder::InsertionGuard guard(builder);
      builder.setInsertionPointToStart(&record.getActual().front());
      actual->visit(*this);
    }
  }
}

const slang::ast::Scope *
SlangASTImporter::analyzedPortScope(const slang::ast::Scope &scope) const {
  using namespace slang::ast;
  if (analysisManager.getAnalyzedScope(scope))
    return &scope;
  auto found = analyzedPortScopes.find(&scope);
  if (found != analyzedPortScopes.end())
    return found->second;

  const Symbol &symbol = scope.asSymbol();
  const auto *body = symbol.as_if<InstanceBodySymbol>();
  const Symbol *member = body ? body->parentInstance : &symbol;
  const Scope *result = nullptr;
  if (member) {
    const Scope *owner = member->getParentScope();
    const Scope *mappedOwner = owner ? analyzedPortScope(*owner) : nullptr;
    if (owner && mappedOwner != owner) {
      const Symbol *counterpart = nullptr;
      if (mappedOwner)
        for (const Symbol &candidate : mappedOwner->members())
          if (candidate.kind == member->kind &&
              candidate.name == member->name &&
              candidate.getIndex() == member->getIndex() &&
              candidate.getSyntax() == member->getSyntax()) {
            if (counterpart) {
              counterpart = nullptr;
              break;
            }
            counterpart = &candidate;
          }
      member = counterpart;
    }
    if (member && body) {
      const auto &instance = member->as<InstanceSymbol>();
      result = instance.getCanonicalBody();
      if (!result)
        result = &instance.body;
    } else if (member) {
      result = member->as_if<Scope>();
    }
  }
  analyzedPortScopes.try_emplace(&scope, result);
  return result;
}

/// Whether a port connection expression names nets only.
static bool namesNets(const slang::ast::Expression &expression) {
  using namespace slang::ast;
  switch (expression.kind) {
  case ExpressionKind::NamedValue:
  case ExpressionKind::HierarchicalValue: {
    const Symbol *symbol = &expression.as<ValueExpressionBase>().symbol;
    if (symbol->kind == SymbolKind::ModportPort) {
      const auto &port = symbol->as<ModportPortSymbol>();
      if (const Expression *connected = port.getConnectionExpr())
        return namesNets(*connected);
      symbol = port.internalSymbol;
    }
    return symbol && symbol->kind == SymbolKind::Net;
  }
  case ExpressionKind::ElementSelect:
    return namesNets(expression.as<ElementSelectExpression>().value());
  case ExpressionKind::RangeSelect:
    return namesNets(expression.as<RangeSelectExpression>().value());
  case ExpressionKind::MemberAccess:
    return namesNets(expression.as<MemberAccessExpression>().value());
  case ExpressionKind::Conversion:
    return namesNets(expression.as<ConversionExpression>().operand());
  case ExpressionKind::Concatenation:
    return llvm::all_of(
        expression.as<ConcatenationExpression>().operands(),
        [](const Expression *operand) { return namesNets(*operand); });
  default:
    return false;
  }
}

bool SlangASTImporter::isPortCoercedToInOut(
    const slang::ast::InstanceSymbol &instance,
    const slang::ast::PortConnection &connection,
    const slang::ast::PortSymbol &port, bool &drivenOnlyByInput) const {
  using slang::analysis::DriverFlags;
  using slang::analysis::ValueDriver;
  using slang::ast::ArgumentDirection;
  using slang::ast::ValueSymbol;

  SmallVector<const ValueSymbol *> endpoints;
  if (port.direction == ArgumentDirection::In) {
    if (port.internalSymbol &&
        slang::ast::ValueSymbol::isKind(port.internalSymbol->kind))
      endpoints.push_back(&port.internalSymbol->as<ValueSymbol>());
    else if (const slang::ast::Expression *expression =
                 port.getInternalExpr()) {
      slang::ast::EvalContext context(instance.body);
      slang::ast::ValuePath::visitPaths(
          *expression, context,
          [&](const slang::ast::ValuePath &path) {
            if (const ValueSymbol *symbol = path.rootSymbol())
              endpoints.push_back(symbol);
          },
          /*skipSelectors=*/true);
    }
    // Slang analyzes one canonical body for equivalent instances. Query its
    // corresponding endpoint as well so coercion is preserved on every
    // elaborated instance, not only the canonical representative.
    if (const slang::ast::Scope *canonical = analyzedPortScope(instance.body);
        canonical && canonical != &instance.body)
      if (const slang::ast::Symbol *canonicalPortSymbol =
              canonical->asSymbol()
                  .as<slang::ast::InstanceBodySymbol>()
                  .findPort(port.name))
        if (canonicalPortSymbol->kind == slang::ast::SymbolKind::Port) {
          const auto &canonicalPort =
              canonicalPortSymbol->as<slang::ast::PortSymbol>();
          if (canonicalPort.internalSymbol &&
              slang::ast::ValueSymbol::isKind(
                  canonicalPort.internalSymbol->kind))
            endpoints.push_back(
                &canonicalPort.internalSymbol->as<ValueSymbol>());
        }
  } else if (port.direction == ArgumentDirection::Out) {
    const slang::ast::Expression *expression = connection.getExpression();
    if (expression &&
        expression->kind == slang::ast::ExpressionKind::Assignment)
      expression = &expression->as<slang::ast::AssignmentExpression>().left();
    if (expression) {
      slang::ast::EvalContext context(instance);
      slang::ast::ValuePath::visitPaths(
          *expression, context,
          [&](const slang::ast::ValuePath &path) {
            if (const ValueSymbol *symbol = path.rootSymbol())
              endpoints.push_back(symbol);
          },
          /*skipSelectors=*/true);
    }
  } else {
    return false;
  }

  const DriverFlags portFlag = port.direction == ArgumentDirection::In
                                   ? DriverFlags::InputPort
                                   : DriverFlags::OutputPort;
  auto overlaps = [](const ValueDriver &lhs, const ValueDriver &rhs) {
    auto lhsBounds = lhs.getBounds();
    auto rhsBounds = rhs.getBounds();
    return lhsBounds.first <= rhsBounds.second &&
           rhsBounds.first <= lhsBounds.second;
  };
  bool sawInputDriver = false;
  bool sawOtherDriver = false;
  for (const ValueSymbol *endpoint : endpoints) {
    std::vector<const ValueDriver *> drivers =
        analysisManager.getDrivers(*endpoint);
    if (drivers.size() > 1)
      sawOtherDriver = true;
    for (const ValueDriver *portDriver : drivers) {
      sawInputDriver |= portDriver->isInputPort();
      sawOtherDriver |= !portDriver->isInputPort();
      if (!portDriver->flags.has(portFlag))
        continue;
      if (port.direction == ArgumentDirection::Out &&
          portDriver->containingSymbol != &instance)
        continue;
      for (const ValueDriver *other : drivers)
        if (other != portDriver && !other->isUnidirectionalPort() &&
            overlaps(*portDriver, *other)) {
          // IEEE 1800-2023 23.3.3.1: an input port may be coerced to inout. An
          // inout port connects to nets only (23.3.3.3), so one connected to a
          // variable or another expression keeps the continuous assignment of
          // an input port and the instance drives its net in addition.
          const slang::ast::Expression *actual = connection.getExpression();
          return port.direction != ArgumentDirection::In || !actual ||
                 namesNets(*actual);
        }
    }
  }
  drivenOnlyByInput = port.direction == ArgumentDirection::In &&
                      sawInputDriver && !sawOtherDriver;
  return false;
}

} // namespace talos::frontend
