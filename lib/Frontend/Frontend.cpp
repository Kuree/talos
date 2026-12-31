//===- Frontend.cpp - Frontend entry points and importer lifecycle --------===//
//
// The entry points (preprocessSystemVerilog, importSystemVerilog,
// getSlangVersion), the slang driver's arguments, the user system tasks slang
// is told about, the DPI declaration checks, and the importer's lifecycle:
// construction, the optional directives, DPI export marking, scope imports, and
// the references resolved once every node exists, importing any referenced
// symbol the walk did not reach.
//
//===----------------------------------------------------------------------===//

#include "talos/Frontend/Frontend.h"

#include "SlangASTImporter.h"

#include "mlir/IR/AttrTypeSubElements.h"
#include "mlir/IR/Verifier.h"

#include "llvm/ADT/SetVector.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/MemoryBuffer.h"

#include "slang/diagnostics/DeclarationsDiags.h"
#include "slang/diagnostics/StatementsDiags.h"
#include "slang/diagnostics/SysFuncsDiags.h"
#include "slang/diagnostics/TextDiagnosticClient.h"
#include "slang/driver/Driver.h"
#include "slang/util/OS.h"
#include "slang/util/VersionInfo.h"

#include <filesystem>
#include <map>

using namespace mlir;

namespace talos::frontend {

namespace {

// IEEE 1800-2023 36.9.1 requires system-task registration to occur prior to
// elaboration or reference resolution. Talos deliberately binds these calls
// late because it loads the registering VPI library when the simulator starts.
// The call keeps its source arguments unevaluated (36.4, 37.42 detail 7), and
// an argument may be empty
// (37.42 detail 8) or name a scope such as an instance (37.42 vpiArgument).
class UserSystemTask final : public slang::ast::SystemSubroutine {
public:
  explicit UserSystemTask(std::string_view name)
      : SystemSubroutine(std::string(name), slang::ast::SubroutineKind::Task) {}

  bool isArgUnevaluated(size_t) const override { return true; }
  bool allowEmptyArgument(size_t) const override { return true; }

  const slang::ast::Expression &
  bindArgument(size_t argIndex, const slang::ast::ASTContext &context,
               const slang::syntax::ExpressionSyntax &syntax,
               const Args &args) const override {
    using namespace slang::ast;
    if (slang::syntax::NameSyntax::isKind(syntax.kind)) {
      // IEEE 1800-2023 23.8: "The name of a module or module instance is
      // sufficient to identify the module and its location in the
      // hierarchy." Resolve the name hierarchically, as $dumpvars resolves
      // a module argument (21.7.1.2).
      LookupResult result;
      Lookup::name(syntax.as<slang::syntax::NameSyntax>(), context,
                   LookupFlags::ForceHierarchical | LookupFlags::AllowRoot |
                       LookupFlags::AllowUnit,
                   result);
      if (result.found && !result.found->isValue() &&
          result.selectors.empty() &&
          (result.found->kind == SymbolKind::Instance ||
           result.found->kind == SymbolKind::InstanceArray ||
           result.found->kind == SymbolKind::Root ||
           result.found->kind == SymbolKind::CompilationUnit))
        return ArbitrarySymbolExpression::fromSyntax(
            context.getCompilation(), syntax.as<slang::syntax::NameSyntax>(),
            context, LookupFlags::AllowRoot | LookupFlags::AllowUnit);
    }
    return SystemSubroutine::bindArgument(argIndex, context, syntax, args);
  }

  const slang::ast::Type &
  checkArguments(const slang::ast::ASTContext &context, const Args &,
                 slang::SourceRange,
                 const slang::ast::Expression *) const override {
    return context.getCompilation().getVoidType();
  }

  slang::ConstantValue
  eval(slang::ast::EvalContext &context, const Args &, slang::SourceRange range,
       const slang::ast::CallExpression::SystemCallInfo &) const override {
    notConst(context, range);
    return {};
  }
};

/// Finds the concurrent assertions and expect statements of the source.
class AssertionSyntaxScan
    : public slang::syntax::SyntaxVisitor<AssertionSyntaxScan> {
public:
  void handle(const slang::syntax::ConcurrentAssertionStatementSyntax &) {
    found = true;
  }

  void handle(const slang::syntax::ClockingPropertyExprSyntax &expr) {
    using slang::syntax::SyntaxKind;
    if (expr.parent && expr.parent->kind == SyntaxKind::OrderedArgument)
      for (auto scope = expr.parent; scope; scope = scope->parent)
        if (scope->kind == SyntaxKind::FunctionDeclaration ||
            scope->kind == SyntaxKind::FinalBlock) {
          samplingClock = true;
          break;
        }
    visitDefault(expr);
  }

  bool found = false;
  bool samplingClock = false;
};

// A sampled function's clock argument selects an event without passing
// time (16.9.3). Slang can bind it as a procedural wait in a function or
// final block. Bind only those invalid event arguments in the call's scope,
// in the nonprocedural context of a sampling clock. Keep diagnostics for
// the new binding and for all ordinary procedural timing controls.
class SamplingClocks
    : public slang::ast::ASTVisitor<SamplingClocks,
                                    slang::ast::VisitFlags::AllGood> {
public:
  void handle(const slang::ast::CallExpression &call) {
    visitDefault(call);
    using namespace slang::ast;
    using namespace slang::syntax;
    if (!call.isSystemCall() || !call.syntax || call.arguments().empty())
      return;
    StringRef name = call.getSubroutineName();
    if (name != "$past" && name != "$rose" && name != "$fell" &&
        name != "$stable" && name != "$changed")
      return;
    const auto *event =
        call.arguments().back()->as_if<ClockingEventExpression>();
    if (!event || !event->timingControl.bad() || clocks.contains(event))
      return;
    const auto *syntax = call.syntax->as_if<InvocationExpressionSyntax>();
    if (!syntax || !syntax->arguments ||
        syntax->arguments->parameters.size() != call.arguments().size())
      return;
    const auto *arg = syntax->arguments->parameters[call.arguments().size() - 1]
                          ->as_if<OrderedArgumentSyntax>();
    const auto *expr =
        arg ? arg->expr->as_if<ClockingPropertyExprSyntax>() : nullptr;
    if (!expr)
      return;
    const auto &system =
        std::get<CallExpression::SystemCallInfo>(call.subroutine);
    ASTContext context(*system.scope, LookupLocation::max,
                       ASTFlags::NonProcedural);
    const auto &clock = TimingControl::bind(*expr->event, context);
    locations.push_back(expr->event->sourceRange().start());
    if (!clock.bad())
      clocks.try_emplace(event, &clock);
  }

  decltype(SlangASTImporter::samplingClocks) clocks;
  SmallVector<slang::SourceLocation> locations;
};

// Slang keeps the statement but diagnoses even a whole user-defined net.
// Only selects are excluded by 6.6.7 and 10.6.2.
class WholeNetOverrides
    : public slang::ast::ASTVisitor<WholeNetOverrides,
                                    slang::ast::VisitFlags::AllGood |
                                        slang::ast::VisitFlags::Bad> {
  void collect(const slang::ast::Expression &target) {
    using namespace slang::ast;
    if (auto *concat = target.as_if<ConcatenationExpression>()) {
      for (const auto *part : concat->operands())
        collect(*part);
    } else if (target.kind == ExpressionKind::NamedValue ||
               target.kind == ExpressionKind::HierarchicalValue) {
      locations.push_back(target.sourceRange.start());
    }
  }

public:
  void handle(const slang::ast::InvalidStatement &statement) {
    if (statement.child)
      statement.child->visit(*this);
  }
  void handle(const slang::ast::ProceduralAssignStatement &statement) {
    if (statement.isForce)
      if (auto *assignment =
              statement.assignment.as_if<slang::ast::AssignmentExpression>())
        collect(assignment->left());
  }
  void handle(const slang::ast::ProceduralDeassignStatement &statement) {
    if (statement.isRelease)
      collect(statement.lvalue);
  }
  SmallVector<slang::SourceLocation> locations;
};

/// A static formal argument of a static subroutine is a static variable that
/// `$dumpvars` may name directly (IEEE 1800-2023 13.4.2, 21.7.1.2). Slang
/// accepts only `SymbolKind::Variable` there and wraps the call and enclosing
/// statements as invalid; recover those calls while keeping errors on
/// automatic, `ref`, and other invalid arguments.
class SystemCallArguments
    : public slang::ast::ASTVisitor<SystemCallArguments,
                                    slang::ast::VisitFlags::Symbols |
                                        slang::ast::VisitFlags::Statements |
                                        slang::ast::VisitFlags::Expressions |
                                        slang::ast::VisitFlags::Bad> {
public:
  void handle(const slang::ast::InstanceSymbol &instance) {
    if (instance.body.isUninstantiated())
      return;
    visitDefault(instance);
  }

  void handle(const slang::ast::GenerateBlockSymbol &block) {
    if (block.isUninstantiated)
      return;
    visitDefault(block);
  }

  // $countdrivers accepts a single bit of a vector net (D.2). Slang
  // checks the argument without looking through packed selects.
  void handle(const slang::ast::CallExpression &call) {
    using namespace slang::ast;
    if (call.isSystemCall() && call.getSubroutineName() == "$countdrivers" &&
        !call.arguments().empty()) {
      const Expression *arg = call.arguments().front();
      if (arg->kind == ExpressionKind::ElementSelect && arg->type->isScalar())
        if (auto *net = arg->getSymbolReference();
            net && net->kind == SymbolKind::Net)
          locations.push_back(arg->sourceRange.start());
    }
    visitDefault(call);
  }

  void handle(const slang::ast::InvalidSymbol &) { sawUnrecovered = true; }
  void handle(const slang::ast::InvalidTimingControl &) {
    sawUnrecovered = true;
  }

  void handle(const slang::ast::InvalidStatement &inv) {
    if (!inv.child) {
      sawUnrecovered = true;
      return;
    }
    bool prevUnrecovered = sawUnrecovered;
    size_t prevRecovered = recoveredExpressions.size();
    sawUnrecovered = false;
    inv.child->visit(*this);
    if (!sawUnrecovered && recoveredExpressions.size() > prevRecovered) {
      recoveredStatements.insert(&inv);
      sawUnrecovered = prevUnrecovered;
    } else {
      sawUnrecovered = true;
    }
  }

  void handle(const slang::ast::InvalidExpression &inv) {
    using namespace slang::ast;
    const auto *call =
        inv.child ? inv.child->as_if<CallExpression>() : nullptr;
    if (!call || !call->isSystemCall() ||
        call->getSubroutineName() != "$dumpvars") {
      sawUnrecovered = true;
      return;
    }
    auto args = call->arguments();
    if (args.empty() || args[0]->bad() || !args[0]->type->isIntegral()) {
      sawUnrecovered = true;
      return;
    }
    SmallVector<const Expression *, 4> formalWrappers;
    SmallVector<slang::SourceLocation, 4> formalLocations;
    bool allArgsOk = true;
    for (size_t i = 1; i != args.size(); ++i) {
      const Expression *arg = args[i];
      if (!arg->bad())
        continue;
      const auto *badArg = arg->as_if<InvalidExpression>();
      const auto *ref =
          badArg && badArg->child
              ? badArg->child->as_if<ArbitrarySymbolExpression>()
              : nullptr;
      const auto *formal = ref && ref->symbol
                               ? ref->symbol->as_if<FormalArgumentSymbol>()
                               : nullptr;
      const Scope *parent = formal ? formal->getParentScope() : nullptr;
      if (formal && formal->lifetime == VariableLifetime::Static &&
          formal->direction != ArgumentDirection::Ref && parent &&
          parent->asSymbol().kind == SymbolKind::Subroutine) {
        formalWrappers.push_back(badArg);
        formalLocations.push_back(ref->sourceRange.start());
      } else {
        allArgsOk = false;
      }
    }
    if (!formalLocations.empty())
      locations.append(formalLocations.begin(), formalLocations.end());
    if (allArgsOk && !formalWrappers.empty()) {
      recoveredExpressions.insert(&inv);
      recoveredExpressions.insert(formalWrappers.begin(), formalWrappers.end());
    } else {
      sawUnrecovered = true;
    }
  }

  llvm::SmallPtrSet<const slang::ast::Statement *, 8> recoveredStatements;
  llvm::SmallPtrSet<const slang::ast::Expression *, 8> recoveredExpressions;
  SmallVector<slang::SourceLocation> locations;

private:
  bool sawUnrecovered = false;
};

/// Slang analyzes one of several equal instances of a module and marks the
/// others as its duplicates. The clock that an assertion takes from its context
/// belongs to one instance, so each instance needs an analysis of its own.
class DuplicateInstanceClear
    : public slang::ast::ASTVisitor<DuplicateInstanceClear,
                                    slang::ast::VisitFlags::Symbols> {
public:
  void handle(const slang::ast::InstanceSymbol &instance) {
    instance.setCanonicalBody(nullptr);
    visitDefault(instance);
  }
};

// Slang resolves a system name only against subroutines registered before
// elaboration (tmp/slang-upstream/ISSUES.md row 3). Collect each unknown name
// written where a user-defined system task may be called: wherever a void
// function call may appear (IEEE 1800-2023 36.5, 13.4), that is, a statement,
// a for-loop step (12.7.1), or a sequence match item (16.11). Timing checks
// are not system tasks (36.3.2, 31.2).
class UserSystemTaskScan
    : public slang::syntax::SyntaxVisitor<UserSystemTaskScan> {
public:
  UserSystemTaskScan(const slang::ast::Compilation &compilation,
                     llvm::SetVector<StringRef> &names)
      : compilation(compilation), names(names) {}

  void handle(const slang::syntax::ExpressionStatementSyntax &statement) {
    note(*statement.expr);
    visitDefault(statement);
  }
  void handle(const slang::syntax::ForLoopStatementSyntax &loop) {
    for (const auto *step : loop.steps)
      note(*step);
    visitDefault(loop);
  }
  void handle(const slang::syntax::SequenceMatchListSyntax &list) {
    using namespace slang::syntax;
    for (const auto *item : list.items) {
      if (item->kind != SyntaxKind::SimplePropertyExpr)
        continue;
      const auto *sequence = item->as<SimplePropertyExprSyntax>().expr.get();
      if (sequence->kind != SyntaxKind::SimpleSequenceExpr ||
          sequence->as<SimpleSequenceExprSyntax>().repetition)
        continue;
      note(*sequence->as<SimpleSequenceExprSyntax>().expr);
    }
    visitDefault(list);
  }

private:
  void note(const slang::syntax::ExpressionSyntax &expression) {
    using namespace slang::syntax;
    const SyntaxNode *callee = &expression;
    if (expression.kind == SyntaxKind::InvocationExpression)
      callee = expression.as<InvocationExpressionSyntax>().left.get();
    if (callee->kind != SyntaxKind::SystemName)
      return;
    slang::parsing::Token name =
        callee->as<SystemNameSyntax>().systemIdentifier;
    StringRef text(name.valueText().data(), name.valueText().size());
    // IEEE 1800-2023 31.2 lists the system timing checks.
    static constexpr StringRef timingChecks[] = {
        "$setup",    "$hold",   "$setuphold", "$recovery",
        "$removal",  "$recrem", "$skew",      "$timeskew",
        "$fullskew", "$period", "$width",     "$nochange"};
    if (name.systemName() != slang::parsing::KnownSystemName::Unknown ||
        compilation.getSystemSubroutine(name.valueText()) ||
        llvm::is_contained(timingChecks, text))
      return;
    names.insert(text);
  }

  const slang::ast::Compilation &compilation;
  llvm::SetVector<StringRef> &names;
};

} // namespace

SlangASTImporter::SlangASTImporter(
    ModuleOp module, const slang::SourceManager &sourceManager,
    const slang::ast::Compilation &compilation,
    const slang::analysis::AnalysisManager &analysisManager,
    const SDFCalls &sdfCalls, bool twoState,
    ArrayRef<slang::BufferID> compilerBuffers, bool enableUPF,
    bool collectVPIReflection,
    const llvm::SmallPtrSetImpl<const slang::ast::SystemSubroutine *>
        &userSystemTasks)
    : builder(module.getContext()), moduleBody(*module.getBody()),
      sourceManager(sourceManager), compilation(compilation),
      analysisManager(analysisManager), sdfCalls(sdfCalls), twoState(twoState),
      compilerBuffers(compilerBuffers), enableUPF(enableUPF),
      collectVPIReflection(collectVPIReflection),
      userSystemTasks(userSystemTasks),
      typeConverter(
          module.getContext(),
          [this](const slang::ast::Symbol &symbol) {
            return getSemanticSymbolReference(symbol);
          },
          twoState) {
  builder.setInsertionPointToStart(module.getBody());
  llvm::StringSet<> classNames;
  for (auto [index, unit] :
       llvm::enumerate(compilation.getRootNoFinalize().compilationUnits)) {
    compilationUnitOrdinals[unit] = index + 1;
    for (const auto &member : unit->members()) {
      const auto *transparent =
          member.as_if<slang::ast::TransparentMemberSymbol>();
      const auto &declaration = transparent ? transparent->wrapped : member;
      if ((declaration.kind == slang::ast::SymbolKind::ClassType ||
           declaration.kind == slang::ast::SymbolKind::GenericClassDef) &&
          !classNames.insert(declaration.name).second)
        ambiguousUnitClassNames.insert(declaration.name);
    }
  }
}

void SlangASTImporter::collectOptionalDirectives() {
  // A design without these directives does not pay for a walk over its
  // tokens, and carries no record of them.
  bool mentioned = false;
  for (slang::BufferID buffer : sourceManager.getAllBuffers()) {
    std::string_view text = sourceManager.getSourceText(buffer);
    mentioned |=
        text.find("`delay_mode_") != std::string_view::npos ||
        text.find("`default_decay_time") != std::string_view::npos ||
        text.find("`default_trireg_strength") != std::string_view::npos;
  }
  if (!mentioned)
    return;
  using slang::parsing::TokenKind;
  using slang::parsing::TriviaKind;
  using slang::syntax::SyntaxKind;
  struct Collector : slang::syntax::SyntaxVisitor<Collector> {
    explicit Collector(SlangASTImporter &importer) : importer(importer) {}
    SlangASTImporter &importer;
    OptionalDirectiveState state;
    slang::parsing::Token replayed;

    void replay(slang::parsing::Token token) {
      for (const slang::parsing::Trivia &trivia : token.trivia()) {
        if (trivia.kind != TriviaKind::Directive || !trivia.syntax())
          continue;
        const slang::syntax::SyntaxNode &directive = *trivia.syntax();
        switch (directive.kind) {
        case SyntaxKind::ResetAllDirective:
          state = {};
          break;
        // E.4 to E.7: each names the delay mode for the modules after it.
        case SyntaxKind::DelayModeDistributedDirective:
          state.delayMode = 3; // vpiDelayModeDistrib
          break;
        case SyntaxKind::DelayModePathDirective:
          state.delayMode = 2; // vpiDelayModePath
          break;
        case SyntaxKind::DelayModeUnitDirective:
          state.delayMode = 4; // vpiDelayModeUnit
          break;
        case SyntaxKind::DelayModeZeroDirective:
          state.delayMode = 5; // vpiDelayModeZero
          break;
        case SyntaxKind::DefaultDecayTimeDirective: {
          slang::parsing::Token time =
              directive.as<slang::syntax::DefaultDecayTimeDirectiveSyntax>()
                  .time;
          if (time.isMissing())
            break;
          if (time.kind == TokenKind::RealLiteral)
            state.decayTime = time.realValue();
          else if (time.kind == TokenKind::IntegerLiteral)
            state.decayTime =
                static_cast<double>(time.intValue().as<uint64_t>().value_or(0));
          else
            state.decayTime = std::numeric_limits<double>::infinity();
          break;
        }
        case SyntaxKind::DefaultTriregStrengthDirective: {
          slang::parsing::Token strength =
              directive
                  .as<slang::syntax::DefaultTriregStrengthDirectiveSyntax>()
                  .strength;
          if (strength.isMissing())
            break;
          // E.3: "The integer constant shall be between 0 and 250."
          std::optional<uint64_t> value = strength.intValue().as<uint64_t>();
          if (!value || *value > 250) {
            mlir::emitError(importer.sourceLocation(strength.location()))
                << "`default_trireg_strength must be between 0 and 250";
            importer.sawInvalidNode = true;
            break;
          }
          state.triregStrength = static_cast<int32_t>(*value);
          break;
        }
        default:
          break;
        }
      }
    }

    void visitToken(slang::parsing::Token token) {
      if (token.valid() && token.location() == replayed.location() &&
          token.rawText().data() == replayed.rawText().data())
        return;
      replay(token);
    }

    void handle(const slang::syntax::ModuleDeclarationSyntax &node) {
      // The declaration's first token carries the directives just before it.
      slang::parsing::Token first = node.getFirstToken();
      replay(first);
      replayed = first;
      importer.optionalDirectives[&node] = state;
      visitDefault(node);
    }
  } collector(*this);
  for (const std::shared_ptr<slang::syntax::SyntaxTree> &tree :
       compilation.getSyntaxTrees())
    tree->root().visit(collector);
}

void SlangASTImporter::markDPIExport(
    const slang::ast::SubroutineSymbol &subroutine, StringRef cIdentifier,
    bool legacy) {
  const slang::syntax::SyntaxNode *syntax = subroutine.getSyntax();
  if (syntax && !dpiExportSyntaxIndexBuilt) {
    for (auto [symbol, operation] : emittedSymbolOperations) {
      if (symbol->kind != slang::ast::SymbolKind::Subroutine)
        continue;
      const auto &candidate = symbol->as<slang::ast::SubroutineSymbol>();
      if (const slang::syntax::SyntaxNode *candidateSyntax =
              candidate.getSyntax())
        dpiExportOperationsBySyntax[candidateSyntax].push_back(operation);
    }
    dpiExportSyntaxIndexBuilt = true;
  }
  // Compilation::getDPIExports() may identify one elaborated clone of a
  // module declaration. Every clone shares the declaration syntax and needs
  // its own scope-specific export bridge downstream.
  bool found = false;
  auto mark = [&](Operation *operation) {
    auto sub = cast<slangir::SubroutineSymbolOp>(operation);
    sub.setDpiExportCIdentifierAttr(builder.getStringAttr(cIdentifier));
    if (legacy)
      sub.setDpiLegacyAttr(builder.getUnitAttr());
    found = true;
  };
  if (syntax) {
    if (auto clones = dpiExportOperationsBySyntax.find(syntax);
        clones != dpiExportOperationsBySyntax.end())
      for (Operation *operation : clones->second)
        mark(operation);
  } else if (auto operation = emittedSymbolOperations.find(&subroutine);
             operation != emittedSymbolOperations.end()) {
    mark(operation->second);
  }
  if (!found) {
    emitError(sourceLocation(subroutine.location))
        << "resolved DPI export subroutine was not imported";
    sawInvalidNode = true;
  }
}

void SlangASTImporter::markSharedDPIExports(
    const slang::ast::Compilation &compilation) {
  struct Collector : slang::syntax::SyntaxVisitor<Collector> {
    void handle(const slang::syntax::DPIExportSyntax &syntax) {
      exports.push_back(&syntax);
    }
    SmallVector<const slang::syntax::DPIExportSyntax *> exports;
  } collector;
  for (const std::shared_ptr<slang::syntax::SyntaxTree> &tree :
       compilation.getSyntaxTrees())
    tree->root().visit(collector);
  for (const slang::syntax::DPIExportSyntax *directive : collector.exports) {
    std::string_view name = directive->name.valueText();
    std::string_view cIdentifier =
        directive->c_identifier ? directive->c_identifier.valueText() : name;
    for (auto [symbol, operation] : emittedSymbolOperations) {
      auto sub = dyn_cast<slangir::SubroutineSymbolOp>(operation);
      if (!sub || symbol->name != name || sub.getDpiExportCIdentifierAttr())
        continue;
      const slang::syntax::SyntaxNode *syntax = symbol->getSyntax();
      if (syntax && syntax->parent == directive->parent) {
        sub.setDpiExportCIdentifierAttr(builder.getStringAttr(cIdentifier));
        if (directive->specString.valueText() == "DPI")
          sub.setDpiLegacyAttr(builder.getUnitAttr());
      }
    }
  }
}

void SlangASTImporter::queueImportScope(const slang::ast::Symbol &import) {
  const auto *scope = import.getParentScope();
  if (!scope || scope->isUninstantiated())
    return;
  Operation *owner = emittedSymbolOperations.lookup(&scope->asSymbol());
  if (isa_and_nonnull<
          slangir::CompilationUnitSymbolOp, slangir::PackageSymbolOp,
          slangir::InstanceBodySymbolOp, slangir::GenerateBlockSymbolOp,
          slangir::SubroutineSymbolOp, slangir::StatementBlockSymbolOp>(
          owner) &&
      queuedImportScopes.insert(scope).second)
    importScopesForVPI.emplace_back(scope, owner);
}

void SlangASTImporter::collectScopeImports(const slang::ast::Scope &scope,
                                           Operation *owner) {
  using namespace slang::ast;
  using namespace slang::syntax;
  // IEEE 1800-2023 37.12 detail 4: an import iterates "only objects
  // actually referenced through the import", so an explicit import that no
  // reference resolves through has no vpiImport object. Slang keys explicit
  // uses by source syntax and records every name a wildcard import binds in
  // the scope; both can include uses that elaboration does not keep
  // (tmp/slang-upstream/ISSUES.md row 4).
  llvm::SmallPtrSet<const Symbol *, 8> imported;
  for (const ExplicitImportSymbol &item :
       scope.membersOfType<ExplicitImportSymbol>()) {
    const auto *syntax = item.getSyntax();
    if (!syntax)
      continue;
    auto [read, written] = compilation.isReferenced(*syntax);
    if (read || written)
      if (const Symbol *target = item.importedSymbol())
        imported.insert(target);
  }
  if (const auto *bindings = scope.getWildcardImportData())
    for (auto [name, target] : bindings->importedSymbols)
      imported.insert(target);

  // IEEE 1800-2023 26.6 and 37.12 detail 4. A named export references an
  // imported declaration. Star exports merely make bindings available.
  if (const auto *package = scope.asSymbol().as_if<PackageSymbol>()) {
    if (const auto *syntax = package->getSyntax())
      for (const auto *member : syntax->as<ModuleDeclarationSyntax>().members) {
        if (member->kind != SyntaxKind::PackageExportDeclaration)
          continue;
        for (const auto *item :
             member->as<PackageExportDeclarationSyntax>().items)
          if (item->item.kind != slang::parsing::TokenKind::Star)
            if (const Symbol *target =
                    package->findForImport(item->item.valueText()))
              imported.insert(target);
      }
  }
  if (imported.empty())
    return;
  SmallVector<const Symbol *, 4> targets(imported.begin(), imported.end());
  llvm::sort(targets, [](const Symbol *lhs, const Symbol *rhs) {
    return lhs->name < rhs->name;
  });
  llvm::append_range(semanticDependencies, targets);
  pendingReferenceArrays.push_back(
      {owner, std::move(targets), builder.getStringAttr("vpi_scope_imports")});
}

LogicalResult SlangASTImporter::finalizeReferences() {
  // ASTVisitor follows ownership edges, while elaborated expressions can
  // reference semantic dependencies outside those roots (for example an
  // anonymous enum's members or declarations in the built-in std package).
  // Materialize that transitive closure beneath the real semantic parent so
  // every SymbolRefAttr remains both resolvable and hierarchically accurate.
  llvm::SmallPtrSet<const slang::ast::Symbol *, 32> scheduled;
  std::multimap<std::string, const slang::ast::Symbol *> worklist;
  size_t nextPending = 0;
  size_t nextDependency = 0;
  size_t nextImportScope = 0;
  auto schedule = [&](const slang::ast::Symbol *symbol) {
    if (!emittedSymbolPaths.contains(symbol) &&
        scheduled.insert(symbol).second) {
      std::string key;
      llvm::raw_string_ostream stream(key);
      // Resolve the importer path before ordering. This gives distinct,
      // deterministic shadow suffixes to Slang's synthesized foreach and
      // block variables that otherwise share name, kind, and source loc.
      stream << getSymbolPath(*symbol) << '\0'
             << static_cast<uint32_t>(symbol->kind) << '\0' << symbol->name
             << '\0';
      slang::SourceLocation location =
          sourceManager.getFullyExpandedLoc(symbol->location);
      if (location.valid() && sourceManager.isFileLoc(location))
        stream << sourceManager.getFileName(location) << ':'
               << sourceManager.getLineNumber(location) << ':'
               << sourceManager.getColumnNumber(location);
      else
        stream << location.buffer().getId() << ':' << location.offset();
      // Multiple synthesized semantic symbols can intentionally share this
      // complete visible key (foreach iterators are the common case).
      // std::multimap keeps their already-deterministic discovery order
      // within the equal-key range instead of dropping dependencies.
      worklist.emplace(std::move(key), symbol);
    }
  };

  // Imports append more references and type dependencies. Consume those
  // append-only vectors incrementally instead of rescanning their complete
  // contents for every newly discovered dependency layer.
  while (nextPending != pendingReferences.size() ||
         nextDependency != semanticDependencies.size() ||
         nextImportScope != importScopesForVPI.size() || !worklist.empty()) {
    while (nextImportScope != importScopesForVPI.size()) {
      auto [scope, owner] = importScopesForVPI[nextImportScope++];
      collectScopeImports(*scope, owner);
    }
    while (nextPending != pendingReferences.size())
      schedule(pendingReferences[nextPending++].target);
    while (nextDependency != semanticDependencies.size())
      schedule(semanticDependencies[nextDependency++]);
    if (worklist.empty())
      continue;

    auto next = worklist.begin();
    const slang::ast::Symbol *symbol = next->second;
    worklist.erase(next);
    if (emittedSymbolPaths.contains(symbol))
      continue;
    importReferencedSymbol(*symbol);
    if (!emittedSymbolPaths.contains(symbol)) {
      emitError(sourceLocation(symbol->location))
          << "referenced slang symbol was not imported: "
          << getSymbolPath(*symbol);
      sawInvalidNode = true;
    }
  }

  if (!deferredBoundFunctions.empty()) {
    AttrTypeReplacer exactReferences;
    exactReferences.addReplacement(
        [&](SymbolRefAttr reference) -> std::optional<Attribute> {
          auto found = deferredBoundFunctions.find(reference);
          if (found == deferredBoundFunctions.end())
            return std::nullopt;
          auto target = emittedSymbolPaths.find(found->second);
          if (target == emittedSymbolPaths.end())
            return std::nullopt; // The dependency import already diagnosed it.
          ArrayRef<std::string> path = target->second;
          SmallVector<FlatSymbolRefAttr> nested;
          for (StringRef component : path.drop_front())
            nested.push_back(
                FlatSymbolRefAttr::get(builder.getContext(), component));
          return SymbolRefAttr::get(builder.getContext(), path.front(), nested);
        });
    for (auto body : moduleBody.getOps<slangir::AssertionBodyOp>())
      body->walk([&](Operation *operation) {
        exactReferences.replaceElementsIn(operation);
      });
  }

  for (const PendingReference &pending : pendingReferences) {
    auto target = emittedSymbolPaths.find(pending.target);
    if (target == emittedSymbolPaths.end()) {
      pending.operation->emitError()
          << "referenced slang symbol was not imported: "
          << getSymbolPath(*pending.target);
      sawInvalidNode = true;
      continue;
    }

    ArrayRef<std::string> targetPath = target->second;
    assert(!targetPath.empty() && "imported symbol has no symbol path");

    SmallVector<FlatSymbolRefAttr> nested;
    for (StringRef component : targetPath.drop_front())
      nested.push_back(FlatSymbolRefAttr::get(builder.getContext(), component));
    auto reference =
        SymbolRefAttr::get(builder.getContext(), targetPath.front(), nested);
    if (pending.dimension) {
      auto original =
          pending.operation->getAttrOfType<ArrayAttr>(pending.attributeName);
      SmallVector<Attribute> dimensions(original.begin(), original.end());
      NamedAttrList dimension(
          cast<DictionaryAttr>(dimensions[*pending.dimension]));
      dimension.set(foreach_metadata::iteratorSymbol, reference);
      dimensions[*pending.dimension] =
          dimension.getDictionary(builder.getContext());
      pending.operation->setAttr(pending.attributeName,
                                 builder.getArrayAttr(dimensions));
    } else {
      pending.operation->setAttr(pending.attributeName, reference);
    }
  }
  for (const PendingReferenceArray &pending : pendingReferenceArrays) {
    SmallVector<Attribute> references;
    references.reserve(pending.targets.size());
    for (const slang::ast::Symbol *symbol : pending.targets) {
      auto target = emittedSymbolPaths.find(symbol);
      if (target == emittedSymbolPaths.end()) {
        pending.operation->emitError()
            << "referenced slang symbol was not imported: "
            << getSymbolPath(*symbol);
        sawInvalidNode = true;
        continue;
      }
      ArrayRef<std::string> targetPath = target->second;
      SmallVector<FlatSymbolRefAttr> nested;
      for (StringRef component : targetPath.drop_front())
        nested.push_back(
            FlatSymbolRefAttr::get(builder.getContext(), component));
      references.push_back(
          SymbolRefAttr::get(builder.getContext(), targetPath.front(), nested));
    }
    pending.operation->setAttr(pending.attributeName,
                               builder.getArrayAttr(references));
  }
  for (const auto &[symbol, operation] : emittedSymbolOperations) {
    if (!isa<slangir::ClassTypeOp, slangir::GenericClassDefSymbolOp>(operation))
      continue;
    const auto &definition = sourceClassDefinition(*symbol);
    if (&definition == symbol)
      continue;
    auto definingOp = emittedSymbolOperations.find(&definition);
    if (definingOp != emittedSymbolOperations.end() &&
        !isa<slangir::SourceClassDefinitionSymbolOp>(definingOp->second))
      continue;
    auto target = emittedSymbolPaths.find(&definition);
    if (target == emittedSymbolPaths.end()) {
      operation->emitError("nested class has no imported lexical definition");
      sawInvalidNode = true;
      continue;
    }
    SmallVector<FlatSymbolRefAttr> nested;
    for (StringRef component :
         ArrayRef<std::string>(target->second).drop_front())
      nested.push_back(FlatSymbolRefAttr::get(builder.getContext(), component));
    operation->setAttr("lexical_definition",
                       SymbolRefAttr::get(builder.getContext(),
                                          target->second.front(), nested));
  }
  for (auto [assertion, event] : deferredAssertionClocks) {
    auto source = externalAssertionEvents.lookup(event);
    Operation *timing = source.context ? source.context : source.block;
    if (!timing)
      continue;
    sim::set<sim::metadata::VpiAssertionClock>(
        assertion, timing->getAttrOfType<IntegerAttr>("node_id"));
    // Checker instantiations may import the same bound context more than
    // once. Preparation will select the local clone for each assertion.
    if (source.context)
      sim::set<sim::metadata::VpiAssertionClockInferred>(
          assertion, builder.getBoolAttr(true));
  }
  return success(!sawInvalidNode);
}

void SlangASTImporter::importReferencedSymbol(
    const slang::ast::Symbol &symbol) {
  if (emittedSymbolPaths.contains(&symbol))
    return;

  const slang::ast::Symbol *parentSymbol = nullptr;
  if (const auto *parent = getImportParent(symbol)) {
    const auto &candidate = parent->asSymbol();
    if (&candidate != &symbol)
      parentSymbol = &candidate;
  }
  if (parentSymbol && !emittedSymbolPaths.contains(parentSymbol))
    importReferencedSymbol(*parentSymbol);
  if (emittedSymbolPaths.contains(&symbol))
    return;

  OpBuilder::InsertionGuard guard(builder);
  SmallVector<std::string, 8> savedPath = std::move(currentSymbolPath);
  currentSymbolPath.clear();
  if (parentSymbol) {
    auto parentOperation = emittedSymbolOperations.find(parentSymbol);
    auto parentPath = emittedSymbolPaths.find(parentSymbol);
    if (parentOperation != emittedSymbolOperations.end() &&
        parentPath != emittedSymbolPaths.end()) {
      Operation *operation = parentOperation->second;
      assert(operation->getNumRegions() == 1 &&
             !operation->getRegion(0).empty());
      builder.setInsertionPointToEnd(&operation->getRegion(0).front());
      currentSymbolPath.assign(parentPath->second.begin(),
                               parentPath->second.end());
    }
  }
  symbol.visit(*this);
  currentSymbolPath = std::move(savedPath);
}

namespace {

static void appendFlag(std::vector<std::string> &arguments, StringRef flag,
                       bool enabled) {
  if (enabled)
    arguments.emplace_back(flag);
}

template <typename Range>
static void appendValues(std::vector<std::string> &arguments, StringRef flag,
                         const Range &values) {
  for (const auto &value : values) {
    arguments.emplace_back(flag);
    arguments.emplace_back(value);
  }
}

static std::vector<std::string>
buildSlangArguments(ArrayRef<std::string> inputs,
                    const FrontendOptions &options) {
  std::vector<std::string> result;
  result.emplace_back("talos");
  result.emplace_back("--std");
  result.emplace_back(options.languageVersion == LanguageVersion::IEEE1800_2017
                          ? "1800-2017"
                          : "1800-2023");

  // IEEE 1800-2023 22.4: a quoted relative `include searches the compiler's
  // current working directory, and optionally user-specified locations.
  // Slang itself searches the including file's directory first.
  llvm::SmallString<256> workingDirectory;
  if (!llvm::sys::fs::current_path(workingDirectory)) {
    result.emplace_back("-I");
    result.emplace_back(workingDirectory.str());
  }
  appendValues(result, "-I", options.includeDirs);
  appendValues(result, "--isystem", options.includeSystemDirs);
  appendValues(result, "-D", options.defines);
  appendValues(result, "-U", options.undefines);
  appendValues(result, "-y", options.libDirs);
  appendValues(result, "-Y", options.libExts);
  for (const LibraryInput &input : options.libraryInputs) {
    result.emplace_back(input.kind == LibraryInputKind::File ? "-v"
                                                             : "--libmap");
    result.push_back(input.path);
  }
  appendValues(result, "--top", options.topModules);
  appendValues(result, "-G", options.paramOverrides);
  // IEEE 1800-2023 11.5.1 and 7.4.5 define what an out-of-range select reads
  // and writes, so simulating one is conforming rather than an error. Slang
  // raises these to errors by default; put the downgrade ahead of the user's
  // own options so `-Werror=range-oob` still wins.
  for (llvm::StringRef warning :
       {"index-oob", "range-oob", "range-width-oob", "format-too-many-args"})
    result.emplace_back(("-Wno-error=" + warning).str());
  // IEEE 1800-2023 11.4.12 forbids unsized constants in concatenations, so
  // the width slang guesses for one is a user error. Like the downgrades
  // above, the user's own -W options come later and still win.
  result.emplace_back("-Werror=unsized-concat");
  appendValues(result, "-W", options.warningOptions);
  // Clause 34 decryption is outside the frontend's supported surface. Use
  // Slang's ordinary diagnostic policy instead of silently skipping source,
  // after the user's options so that no warning option can skip it either.
  result.emplace_back("-Werror=protected-envelope");
  appendValues(result, "--suppress-warnings", options.suppressWarningsPaths);

  appendFlag(result, "--single-unit", options.singleUnit);
  appendFlag(result, "--libraries-inherit-macros",
             options.librariesInheritMacros);
  appendFlag(result, "--allow-use-before-declare",
             options.allowUseBeforeDeclare);
  appendFlag(result, "--ignore-unknown-modules", options.ignoreUnknownModules);

  if (options.maxIncludeDepth) {
    result.emplace_back("--max-include-depth");
    result.push_back(std::to_string(*options.maxIncludeDepth));
  }
  if (options.errorLimit) {
    result.emplace_back("--error-limit");
    result.push_back(std::to_string(*options.errorLimit));
  }
  if (options.timeScale) {
    result.emplace_back("--timescale");
    result.push_back(*options.timeScale);
  }
  result.emplace_back("--timing");
  switch (options.minTypMax) {
  case MinTypMax::Min:
    result.emplace_back("min");
    break;
  case MinTypMax::Typ:
    result.emplace_back("typ");
    break;
  case MinTypMax::Max:
    result.emplace_back("max");
    break;
  }
  if (options.numThreads) {
    result.emplace_back("-j");
    result.push_back(std::to_string(*options.numThreads));
  }
  result.insert(result.end(), options.slangArgs.begin(),
                options.slangArgs.end());

  // Make filenames beginning with '-' unambiguously positional.
  result.emplace_back("--");
  result.insert(result.end(), inputs.begin(), inputs.end());
  return result;
}

/// Slang reads standard input for the input '-' only under the name
/// weakly_canonical("-"), and libc++ resolves that to a file in the working
/// directory. Cache standard input under that name instead, so slang's own
/// load still reads it in input order.
static bool cacheStandardInput(slang::driver::Driver &driver,
                               ArrayRef<std::string> inputs,
                               const FrontendOptions &options) {
  if (!llvm::is_contained(inputs, "-"))
    return true;
  std::error_code error;
  std::filesystem::path name = std::filesystem::weakly_canonical("-", error);
  // Slang reports a resolution failure itself.
  if (error)
    return true;
  std::optional<std::string> *cache = options.standardInputCache;
  if (cache && *cache) {
    driver.sourceManager.assignText(slang::getU8Str(name), **cache);
    return true;
  }
  // Slang can read it itself when nothing else will need it.
  if (name == "-" && !cache)
    return true;
  llvm::ErrorOr<std::unique_ptr<llvm::MemoryBuffer>> text =
      llvm::MemoryBuffer::getSTDIN();
  if (!text) {
    llvm::errs() << "error: could not read standard input: "
                 << text.getError().message() << '\n';
    return false;
  }
  if (cache)
    *cache = (*text)->getBuffer().str();
  driver.sourceManager.assignText(slang::getU8Str(name), (*text)->getBuffer());
  return true;
}

// The DPI interprets an enum according to its base type (35.5.6).
static const slang::ast::Type &dpiBaseType(const slang::ast::Type &type) {
  const auto &canonical = type.getCanonicalType();
  if (auto *enumeration = canonical.as_if<slang::ast::EnumType>())
    return dpiBaseType(enumeration->baseType);
  return canonical;
}

// 35.5.4 requires the bounds of every declared array dimension even when
// Slang considers two types equivalent by width. H.7.3 and H.7.4 also
// distinguish a packed vector from a scalar C integer of the same width.
static bool sameDPIShape(const slang::ast::Type &lhs,
                         const slang::ast::Type &rhs,
                         bool insidePacked = false) {
  using namespace slang::ast;
  const auto &a = dpiBaseType(lhs);
  const auto &b = dpiBaseType(rhs);
  if (&a == &b)
    return true;
  if (a.kind != b.kind) {
    // 6.22.1(e): a predefined integer and an explicitly ranged simple vector
    // can be matching types. Integer and time already use a vector in C.
    // A two-state atom has the same C representation only inside packed data.
    auto *atom = a.as_if<PredefinedIntegerType>();
    auto *packed = b.as_if<PackedArrayType>();
    if (!atom) {
      atom = b.as_if<PredefinedIntegerType>();
      packed = a.as_if<PackedArrayType>();
    }
    return atom && packed && (atom->isFourState || insidePacked) &&
           atom->isMatching(*packed);
  }
  if (auto *left = a.as_if<DPIOpenArrayType>()) {
    auto &right = b.as<DPIOpenArrayType>();
    return left->isPacked == right.isPacked &&
           sameDPIShape(left->elementType, right.elementType, left->isPacked);
  }
  if (auto *left = a.as_if<FixedSizeUnpackedArrayType>()) {
    auto &right = b.as<FixedSizeUnpackedArrayType>();
    return left->range == right.range &&
           sameDPIShape(left->elementType, right.elementType);
  }
  if (auto *left = a.as_if<PackedArrayType>()) {
    auto &right = b.as<PackedArrayType>();
    return left->range == right.range && a.isSigned() == b.isSigned() &&
           sameDPIShape(left->elementType, right.elementType, true);
  }
  if (a.isStruct() || a.isUnion()) {
    if (!a.isEquivalent(b))
      return false;
    auto fields = [](const slang::ast::Type &type) {
      return type.as<Scope>().membersOfType<FieldSymbol>();
    };
    return llvm::equal(
        fields(a), fields(b), [&](const FieldSymbol &l, const FieldSymbol &r) {
          return sameDPIShape(l.getType(), r.getType(), a.isIntegral());
        });
  }
  return a.isMatching(b);
}

} // namespace

LogicalResult SlangASTImporter::checkDPIDeclarations() const {
  if (!hasDPIImports && compilation.getDPIExports().empty())
    return success();
  using Source = slang::ast::SubroutineSymbol;
  struct Declaration {
    slangir::SubroutineSymbolOp op;
    const Source *source;
    StringAttr name;
  };
  SmallVector<Declaration> declarations;
  for (const auto &[symbol, operation] : emittedSymbolOperations) {
    auto sub = dyn_cast<slangir::SubroutineSymbolOp>(operation);
    if (!sub)
      continue;
    StringAttr name = sub.getDpiCIdentifierAttr();
    if (!name)
      name = sub.getDpiExportCIdentifierAttr();
    if (name && !symbol->getParentScope()->isUninstantiated())
      declarations.push_back({sub, &symbol->as<Source>(), name});
  }
  // Retain elaboration order in diagnostics across hash-table iteration and
  // across the multiple declarations from parameterized instances.
  llvm::sort(declarations, [](Declaration a, Declaration b) {
    return a.op.getNodeId() < b.op.getNodeId();
  });
  llvm::DenseMap<StringAttr, Declaration *> first;
  bool invalid = false;
  for (auto &decl : declarations) {
    auto [it, inserted] = first.try_emplace(decl.name, &decl);
    if (inserted)
      continue;
    auto &previous = *it->second;
    // Slang has already checked directions and subroutine properties. Use the
    // declared source types before any --two-state projection changes them.
    if (decl.op.getDpiLegacy() == previous.op.getDpiLegacy() &&
        sameDPIShape(decl.source->getReturnType(),
                     previous.source->getReturnType()) &&
        llvm::equal(decl.source->getArguments(),
                    previous.source->getArguments(), [](auto *l, auto *r) {
                      return sameDPIShape(l->getType(), r->getType());
                    }))
      continue;
    auto diagnostic = emitError(decl.op.getLoc())
                      << "DPI declarations for C identifier '"
                      << decl.name.getValue()
                      << "' must have matching types, array dimensions and DPI "
                         "version strings";
    diagnostic.attachNote(previous.op.getLoc()) << "previous declaration here";
    invalid = true;
  }
  return failure(invalid);
}

namespace {

struct DPIImportNames
    : slang::ast::ASTVisitor<DPIImportNames, slang::ast::VisitFlags::Statements> {
  llvm::StringSet<> names;

  void handle(const slang::ast::SubroutineSymbol &sub) {
    if (sub.flags.has(slang::ast::MethodFlags::DPIImport) &&
        !sub.getParentScope()->isUninstantiated()) {
      const auto &syntax = sub.getSyntax()->as<slang::syntax::DPIImportSyntax>();
      StringRef name = syntax.c_identifier.valueText();
      names.insert(name.empty() ? StringRef(sub.name) : name);
    }
    visitDefault(sub);
  }
};

} // namespace

FailureOr<std::string>
preprocessSystemVerilog(ArrayRef<std::string> inputFilenames,
                        const FrontendOptions &options) {
  slang::driver::Driver driver;
  driver.addStandardArgs();

  std::vector<std::string> arguments =
      buildSlangArguments(inputFilenames, options);
  SmallVector<const char *> argv;
  argv.reserve(arguments.size());
  for (const std::string &argument : arguments)
    argv.push_back(argument.c_str());

  bool succeeded = false;
  std::string output;
  std::string diagnostics;
  {
    auto capture = slang::OS::captureOutput();
    slang::bitmask<slang::driver::PreprocessOutputFlags> flags;
    succeeded =
        driver.parseCommandLine(static_cast<int>(argv.size()), argv.data()) &&
        driver.processOptions() &&
        cacheStandardInput(driver, inputFilenames, options);
    if (succeeded) {
      succeeded = driver.runPreprocessor(flags);
    }
    output = slang::OS::capturedStdout;
    diagnostics = slang::OS::capturedStderr;
  }
  if (!diagnostics.empty())
    llvm::errs() << diagnostics;
  if (!succeeded)
    return failure();
  return output;
}

namespace {

/// Prints the diagnostics of the source with the options of the driver.
class SourceDiagnostics final : public slang::DiagnosticClient {
public:
  SourceDiagnostics(const slang::driver::Driver &driver,
                    const FrontendOptions &options)
      : driver(driver), output(*driver.textDiagClient), options(options) {}

  void report(const slang::ReportedDiagnostic &diagnostic) override {
    // A scheduler retry has the same source diagnostics. Filter the text
    // after severity resolution: -Wnone still permits explicit overrides
    // such as -Wno-error=index-oob. Errors retain all their notes.
    if (options.warningsAlreadyReported &&
        diagnostic.severity == slang::DiagnosticSeverity::Warning)
      return;
    const slang::DiagCode code = diagnostic.originalDiagnostic.code;
    if (code != slang::diag::DupTimingPath &&
        code != slang::diag::InvalidPulseStyle)
      return output.report(diagnostic);
    // One line is enough to find these declarations.
    slang::ReportedDiagnostic line = diagnostic;
    line.notes.clear();
    output.showSourceLine(false);
    output.showIncludeStack(false);
    output.showMacroExpansion(false);
    output.report(line);
    output.showMacroExpansion(driver.options.diagMacroExpansion.value_or(true));
    output.showIncludeStack(driver.options.diagIncludeStack.value_or(true));
    output.showSourceLine(driver.options.diagSourceLine.value_or(true));
  }

private:
  const slang::driver::Driver &driver;
  slang::TextDiagnosticClient &output;
  const FrontendOptions &options;
};

} // namespace

FailureOr<OwningOpRef<ModuleOp>>
importSystemVerilog(ArrayRef<std::string> inputFilenames, MLIRContext &context,
                    const FrontendOptions &options, bool verifyIR,
                    llvm::function_ref<bool(const llvm::StringSet<> &)>
                        hasVPIReader) {
  slang::driver::Driver driver;
  driver.diagEngine.removeClient(driver.textDiagClient);
  driver.diagEngine.addClient(
      std::make_shared<SourceDiagnostics>(driver, options));
  driver.addStandardArgs();
  driver.diagEngine.setMessage(
      slang::diag::DPISpecDisallowed,
      "'DPI' is deprecated and should be replaced with 'DPI-C', which may "
      "require changes to the application's C code");

  std::vector<std::string> arguments =
      buildSlangArguments(inputFilenames, options);
  SmallVector<const char *> argv;
  argv.reserve(arguments.size());
  for (const std::string &argument : arguments)
    argv.push_back(argument.c_str());

  if (!driver.parseCommandLine(static_cast<int>(argv.size()), argv.data()) ||
      !driver.processOptions() ||
      !cacheStandardInput(driver, inputFilenames, options))
    return failure();
  if (!driver.parseAllSources())
    return failure();

  AssertionSyntaxScan assertions;
  for (const auto &tree : driver.syntaxTrees)
    if (!assertions.found || !assertions.samplingClock)
      tree->root().visit(assertions);
  // Analysis needs the bodies that it reads to be elaborated.
  if (assertions.found)
    driver.options.compilationFlags
        [slang::ast::CompilationFlags::DisableInstanceCaching] = true;
  std::unique_ptr<slang::ast::Compilation> compilation =
      driver.createCompilation();
  SmallVector<slang::BufferID, 1> compilerBuffers;
  if (options.enableUPF) {
    // IEEE 1801-2018 11.2.3.3.4/.5: the public functions retain normal SV
    // argument binding/defaults. The private intrinsic is nonconstant and is
    // lowered as an effectful simulation operation, never as DPI or Tcl.
    // Adding a timed package to an untimed design (or the reverse) triggers
    // Slang's MissingTimeScale diagnostic. Reuse an existing design element's
    // complete scale, if any, before bodies/imports are bound. This neither
    // introduces a time scale in an untimed design nor tightens its precision.
    std::optional<slang::TimeScale> scale;
    for (const auto *symbol : compilation->getDefinitions())
      if (const auto *definition =
              symbol->as_if<slang::ast::DefinitionSymbol>();
          definition && definition->timeScale)
        scale = definition->timeScale;
    for (const auto *package : compilation->getPackages())
      if (package->timeScale)
        scale = package->timeScale;
    std::string package = "package UPF;\n";
    if (scale)
      package += "timeunit " + scale->base.toString() + "; timeprecision " +
                 scale->precision.toString() + ";\n";
    package += R"sv(
  typedef bit upfBooleanT;
  typedef string upfStringT;
  typedef real upfRealT;
  // IEEE 1801-2018 11.2.2/11.2.4: public state and voltage are signed32
  // fields. This packed64 layout differs from the simulator's private root.
  typedef int upfIntegerT;
  typedef enum {OFF, FULL_ON, PARTIAL_ON, UNDETERMINED} upfSupplyStateE;
  typedef struct packed {
    upfSupplyStateE state;
    upfIntegerT voltage;
  } upfSupplyTypeT;
  typedef upfSupplyStateE state;
  typedef upfSupplyTypeT supply_net_type;

  // 11.2.3.5.4/.5: ordinary SV conversions, including integer rounding.
  function automatic upfIntegerT upf_convert_real_volts_to_int_uvolts(upfRealT volt);
    return volt * 1.0E6;
  endfunction
  function automatic upfRealT upf_convert_int_uvolts_to_real_volts(upfIntegerT uvolt);
    return uvolt / 1.0E6;
  endfunction
  // 11.2.3.2.6-.9: query once, then expose the sampled value through value
  // accessors. PARTIAL_ON interpretation is known only after UPF execution
  // (6.47), so that branch consults a nonconstant compiler intrinsic.
  function automatic upfSupplyTypeT get_supply_value(string name);
    bit [63:0] raw;
    upfSupplyTypeT result;
    raw = $talos_upf_supply_read(name);
    result.state = upfSupplyStateE'(raw[1:0]);
    result.voltage = raw[33:2];
    return result;
  endfunction
  function automatic upfRealT get_supply_voltage(upfSupplyTypeT arg);
    return upf_convert_int_uvolts_to_real_volts(arg.voltage);
  endfunction
  function automatic upfSupplyStateE get_supply_state(upfSupplyTypeT arg);
    return arg.state;
  endfunction
  function automatic upfBooleanT get_supply_on_state(upfSupplyTypeT arg);
    if (arg.state === FULL_ON) return 1'b1;
    if (arg.state === PARTIAL_ON) return $talos_upf_partial_on_is_on();
    return 1'b0;
  endfunction

  // IEEE 1801-2018 11.2.3.3.7 (upf.txt:21243-21259).
  function automatic upfBooleanT set_supply_state(upfStringT object_name,
                                                 upfSupplyStateE supply_state);
    return $talos_upf_supply_set_state(object_name, int'(supply_state));
  endfunction

  // IEEE 1801-2018 11.2.3.3.9 (upf.txt:21375-21391).
  function automatic upfBooleanT set_power_state(upfStringT object_name,
                                                upfStringT power_state);
    return $talos_upf_set_power_state(object_name, power_state);
  endfunction

  function automatic upfBooleanT supply_on(upfStringT supply_name, upfRealT value = 1.0);
    return $talos_upf_supply_control(supply_name, value, FULL_ON);
  endfunction
  function automatic upfBooleanT supply_off(upfStringT supply_name);
    return $talos_upf_supply_control(supply_name, 0.0, OFF);
  endfunction
  function automatic upfBooleanT supply_partial_on(upfStringT supply_name, upfRealT value = 1.0);
    return $talos_upf_supply_control(supply_name, value, PARTIAL_ON);
  endfunction
endpackage
)sv";
    auto tree = slang::syntax::SyntaxTree::fromText(
        package, driver.sourceManager, "<talos-UPF>");
    for (auto buffer : tree->getSourceBufferIds())
      compilerBuffers.push_back(buffer);
    compilation->addSyntaxTree(tree);
  }

  if (options.enableUPF) {
    compilation->addSystemSubroutine(
        std::make_shared<slang::ast::NonConstantFunction>(
            "$talos_upf_supply_control", compilation->getBitType(), 3,
            std::vector<const slang::ast::Type *>{&compilation->getStringType(),
                                                  &compilation->getRealType(),
                                                  &compilation->getIntType()}));
    compilation->addSystemSubroutine(
        std::make_shared<slang::ast::NonConstantFunction>(
            "$talos_upf_supply_set_state", compilation->getBitType(), 2,
            std::vector<const slang::ast::Type *>{&compilation->getStringType(),
                                                  &compilation->getIntType()}));
    compilation->addSystemSubroutine(
        std::make_shared<slang::ast::NonConstantFunction>(
            "$talos_upf_set_power_state", compilation->getBitType(), 2,
            std::vector<const slang::ast::Type *>{
                &compilation->getStringType(), &compilation->getStringType()}));
    compilation->addSystemSubroutine(
        std::make_shared<slang::ast::NonConstantFunction>(
            "$talos_upf_supply_read", compilation->getType(64, {}), 1,
            std::vector<const slang::ast::Type *>{
                &compilation->getStringType()}));
    compilation->addSystemSubroutine(
        std::make_shared<slang::ast::NonConstantFunction>(
            "$talos_upf_partial_on_is_on", compilation->getBitType(), 0,
            std::vector<const slang::ast::Type *>{}));
  }
  llvm::SmallPtrSet<const slang::ast::SystemSubroutine *, 4> userSystemTasks;
  if (options.deferUserSystemTasks) {
    llvm::SetVector<StringRef> names;
    UserSystemTaskScan scan(*compilation, names);
    for (const auto &tree : compilation->getSyntaxTrees())
      tree->root().visit(scan);
    for (StringRef name : names) {
      auto task = std::make_shared<UserSystemTask>(
          std::string_view(name.data(), name.size()));
      userSystemTasks.insert(task.get());
      compilation->addSystemSubroutine(task);
    }
  }
  SamplingClocks sampling;
  // Bind before slang freezes the diagnostic list, so errors in a clock
  // expression (such as an undeclared identifier) are reported too.
  if (assertions.samplingClock)
    compilation->getRoot().visit(sampling);
  SystemCallArguments systemArgs;
  if (llvm::any_of(compilation->getAllDiagnostics(),
                   [](const slang::Diagnostic &diag) {
                     return diag.code == slang::diag::ExpectedModOrVarName ||
                            diag.code == slang::diag::ExpectedNetRef;
                   }))
    compilation->getRoot().visit(systemArgs);
  WholeNetOverrides wholeNets;
  if (llvm::any_of(compilation->getAllDiagnostics(), [](const auto &diag) {
        return diag.code == slang::diag::BadForceNetType;
      }))
    compilation->getRoot().visit(wholeNets);
  driver.diagEngine.setMessage(
      slang::diag::BadForceNetType,
      "cannot force or release a select of a user-defined net");
  // A pulse style must precede every path to the output (30.7.4.1).
  driver.diagEngine.setSeverity(slang::diag::InvalidPulseStyle,
                                slang::DiagnosticSeverity::Error);
  driver.diagEngine.setMessage(slang::diag::InvalidPulseStyle,
                               "declare {0} before the module path to '{1}'");
  if (sampling.locations.empty() && systemArgs.locations.empty() &&
      wholeNets.locations.empty()) {
    driver.reportCompilation(*compilation, /*quiet=*/true);
  } else {
    for (const auto &diag : compilation->getAllDiagnostics()) {
      if (diag.code == slang::diag::BadForceNetType &&
          llvm::is_contained(wholeNets.locations, diag.location))
        continue;
      if (diag.code == slang::diag::TimingInFuncNotAllowed &&
          llvm::is_contained(sampling.locations, diag.location))
        continue;
      if ((diag.code == slang::diag::ExpectedModOrVarName ||
           diag.code == slang::diag::ExpectedNetRef) &&
          llvm::is_contained(systemArgs.locations, diag.location))
        continue;
      driver.diagEngine.issue(diag);
    }
  }
  if (assertions.found) {
    DuplicateInstanceClear clear;
    compilation->getRoot().visit(clear);
  }

  // Slang's value-driver checks are part of semantic analysis rather than
  // AST construction. Run them through the driver so their diagnostics cross
  // the frontend boundary as well; otherwise illegal mixed procedural /
  // continuous assignments and multiple continuous assignments to variables
  // are silently imported as executable IR.
  std::unique_ptr<slang::analysis::AnalysisManager> analysisManager =
      driver.runAnalysis(*compilation);
  if (!driver.reportDiagnostics(/*quiet=*/true))
    return failure();

  bool collectVPIReflection = options.collectVPIReflection;
  if (collectVPIReflection && hasVPIReader) {
    DPIImportNames imports;
    compilation->getRoot().visit(imports);
    collectVPIReflection = hasVPIReader(imports.names);
  }

  std::unique_ptr<SDFCalls> sdfCalls =
      findSDFCalls(*compilation, driver.sourceManager, options.sdfLimits);
  if (!sdfCalls)
    return failure();

  OwningOpRef<ModuleOp> module(ModuleOp::create(UnknownLoc::get(&context)));
  cov::set<cov::LanguageVersion>(
      (*module),
      IntegerAttr::get(IntegerType::get(&context, 32),
                       options.languageVersion == LanguageVersion::IEEE1800_2017
                           ? 2017
                           : 2023));
  if (options.collectCoverageSourceFiles) {
    llvm::StringSet<> uniquePaths;
    SmallVector<std::string> paths;
    for (auto buffer : driver.sourceManager.getAllBuffers()) {
      if (llvm::is_contained(compilerBuffers, buffer))
        continue;
      slang::SourceManager::BufferKind kind =
          driver.sourceManager.getBufferKind(buffer);
      if (kind == slang::SourceManager::BufferKind::Macro ||
          kind == slang::SourceManager::BufferKind::MacroArg)
        continue;
      std::string path =
          driver.sourceManager.getFullPath(buffer).generic_string();
      if (path.empty())
        path = std::string(driver.sourceManager.getRawFileName(buffer));
      if (!path.empty() && uniquePaths.insert(path).second)
        paths.push_back(std::move(path));
    }
    llvm::sort(paths);
    SmallVector<Attribute> attributes;
    attributes.reserve(paths.size());
    for (const std::string &path : paths)
      attributes.push_back(StringAttr::get(&context, path));
    cov::set<cov::SourceFiles>((*module), ArrayAttr::get(&context, attributes));
  }
  SlangASTImporter importer(*module, driver.sourceManager, *compilation,
                            *analysisManager, *sdfCalls, options.twoState,
                            compilerBuffers, options.enableUPF,
                            collectVPIReflection, userSystemTasks);
  importer.samplingClocks = std::move(sampling.clocks);
  importer.recoveredDumpVarsStatements =
      std::move(systemArgs.recoveredStatements);
  importer.recoveredDumpVarsExpressions =
      std::move(systemArgs.recoveredExpressions);
  // Definitions are kept in Compilation's deterministic definition map and
  // are not children of RootSymbol. Import them explicitly so modules,
  // interfaces, programs, and primitives remain represented even when they
  // have no elaborated instance.
  importer.collectOptionalDirectives();
  importer.pulseRejectPercent = options.pulseRejectPercent;
  importer.pulseErrorPercent = options.pulseErrorPercent;
  if (!importer.annotateSDF(options.sdfLimits))
    return failure();
  for (const slang::ast::Symbol *definition : compilation->getDefinitions())
    definition->visit(importer);
  compilation->getRoot().visit(importer);
  if (failed(importer.finalizeReferences()) || !importer.succeeded())
    return failure();
  for (const slang::ast::Compilation::DPIExport &entry :
       compilation->getDPIExports())
    importer.markDPIExport(*entry.subroutine, entry.cIdentifier,
                           entry.syntax->specString.valueText() == "DPI");
  importer.markSharedDPIExports(*compilation);
  if (!importer.succeeded() || failed(importer.checkDPIDeclarations()))
    return failure();

  // Anonymous and typedef enums need not have an imported declaration node.
  // Preserve their exact domains before releasing the elaborated AST.
  if (ArrayAttr domains = importer.getEnumDomains(); !domains.empty())
    (*module)->setAttr("talos.enum_domains", domains);

  if (verifyIR && failed(verify(*module))) {
    emitError(UnknownLoc::get(&context))
        << "imported Slang dialect IR failed verification";
    return failure();
  }
  return module;
}

std::string getSlangVersion() {
  return "slang version " + slang::VersionInfo::getVersionString();
}

} // namespace talos::frontend
