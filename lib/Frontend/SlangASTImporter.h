//===- SlangASTImporter.h - The SystemVerilog importer ----------*- C++ -*-===//
//
// SlangASTImporter walks slang's elaborated semantic AST and builds the Slang
// dialect module: one operation per AST node, with attributes for what the node
// carries and symbol references between them. Its members live in the
// Frontend*.cpp files; SlangTypeConverter turns slang types into Slang dialect
// types. This header is private to lib/Frontend.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_LIB_FRONTEND_SLANGASTIMPORTER_H
#define TALOS_LIB_FRONTEND_SLANGASTIMPORTER_H

#include "SDF.h"

#include "talos/Dialect/ClassPath.h"
#include "talos/Dialect/ForeachLoopMetadata.h"
#include "talos/Dialect/Simulation/SimulationDialect.h"
#include "talos/Dialect/Slang/SlangOps.h"
#include "talos/Reflection/DesignReflection.h"
#include "talos/Reflection/VPIAssertionExpressionSlots.h"
#include "talos/Runtime/TimingPathDelays.h"

#include "mlir/IR/Builders.h"
#include "mlir/IR/BuiltinAttributes.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/Diagnostics.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/SmallString.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/Support/ErrorHandling.h"
#include "llvm/Support/raw_ostream.h"

#include "slang/analysis/AnalysisManager.h"
#include "slang/analysis/ValueDriver.h"
#include "slang/ast/ASTContext.h"
#include "slang/ast/ASTVisitor.h"
#include "slang/ast/EvalContext.h"
#include "slang/ast/Lookup.h"
#include "slang/ast/SemanticFacts.h"
#include "slang/ast/SystemSubroutine.h"
#include "slang/ast/TypeProvider.h"
#include "slang/ast/expressions/ConversionExpression.h"
#include "slang/ast/expressions/Operator.h"
#include "slang/ast/symbols/PortSymbols.h"
#include "slang/ast/symbols/SubroutineSymbols.h"
#include "slang/ast/symbols/VariableSymbols.h"
#include "slang/ast/types/TypePrinter.h"
#include "slang/numeric/Time.h"
#include "slang/syntax/AllSyntax.h"
#include "slang/syntax/SyntaxTree.h"
#include "slang/syntax/SyntaxVisitor.h"
#include "slang/util/String.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <concepts>
#include <deque>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <variant>
#include <vector>

// ASTVisitor dispatches these nested production classes by their unqualified
// names inside RandSeqProductionSymbol. These aliases let the common inventory
// name both the exact C++ overload and its concrete ODS operation.
namespace slang::ast {
using ProdItem = RandSeqProductionSymbol::ProdItem;
using CodeBlockProd = RandSeqProductionSymbol::CodeBlockProd;
using IfElseProd = RandSeqProductionSymbol::IfElseProd;
using RepeatProd = RandSeqProductionSymbol::RepeatProd;
using CaseProd = RandSeqProductionSymbol::CaseProd;
} // namespace slang::ast

namespace talos::frontend {

/// The signal that a clocking event or the expression of a clockvar names, or
/// null for another expression. An input of another clocking block is no
/// signal: it changes when that block samples it (IEEE 1800-2023 14.13).
const slang::ast::Symbol *
getDirectClockSignal(const slang::ast::Expression &expression);

/// One SDF annotation of a timing path's delays or pulse limits.
using PathAnnotation = SDFAnnotationDatabase::DelayAnnotation;

/// One update to a timing path, in SDF file order: a delay annotation
/// (Delay), a pulse-limit annotation (Pulse), or the values a LABEL entry
/// gives (Label).
struct PathAnnotationEvent {
  enum Kind { Delay, Pulse, Label };
  const PathAnnotation *annotation;
  Kind kind;
  // LABEL's first element is a mask of canonical transitions and authored
  // pulse roles. Following elements give each affected value, or -1 when
  // it could not be evaluated.
  mlir::DenseI64ArrayAttr label;
};

// Defined in FrontendTypes.cpp.

/// The type `type` names once its type aliases are followed.
const slang::ast::Type &unwrapTypeAliases(const slang::ast::Type &type);

/// Whether `sourceType` is signed as a whole: a packed array of a signed
/// typedef is not (see the definition).
bool isWholeTypeSigned(const slang::ast::Type &sourceType);

/// The Slang dialect counterpart of a slang enumeration value.
slangir::ArgumentDirection convertEnum(slang::ast::ArgumentDirection direction);
slangir::DriveStrength convertEnum(slang::ast::DriveStrength strength);
slangir::ChargeStrength convertEnum(slang::ast::ChargeStrength strength);
slangir::DefinitionKind convertEnum(slang::ast::DefinitionKind kind);
slangir::ProceduralBlockKind convertEnum(slang::ast::ProceduralBlockKind kind);
slangir::StatementBlockKind convertEnum(slang::ast::StatementBlockKind kind);
slangir::SubroutineKind convertEnum(slang::ast::SubroutineKind kind);
slangir::UnaryOperator convertEnum(slang::ast::UnaryOperator op);
slangir::BinaryOperator convertEnum(slang::ast::BinaryOperator op);
slangir::UniquePriorityCheck convertEnum(slang::ast::UniquePriorityCheck check);
slangir::CaseCondition
convertEnum(slang::ast::CaseStatementCondition condition);
slangir::AssertionKind convertEnum(slang::ast::AssertionKind kind);
slangir::CoverageBinKind
convertEnum(slang::ast::CoverageBinSymbol::BinKind kind);
slangir::EdgeKind convertEnum(slang::ast::EdgeKind edge);
slangir::RangeSelectionKind convertEnum(slang::ast::RangeSelectionKind kind);
slangir::VariableLifetime convertEnum(slang::ast::VariableLifetime lifetime);
slangir::Visibility convertEnum(slang::ast::Visibility visibility);
slangir::RandMode convertEnum(slang::ast::RandMode mode);
slangir::IntegralFlavor convertEnum(slang::ast::ScalarType::Kind kind);
slangir::IntegralFlavor
convertEnum(slang::ast::PredefinedIntegerType::Kind kind);
slangir::NetKind convertEnum(slang::ast::NetType::NetKind kind);
slangir::CoverageTransitionRepeatKind
convertEnum(slang::ast::CoverageBinSymbol::TransRangeList::RepeatKind kind);
slangir::NetExpansionHint
convertEnum(slang::ast::NetSymbol::ExpansionHint hint);
slangir::AssertionUnaryOperator
convertEnum(slang::ast::UnaryAssertionOperator op);
slangir::AssertionBinaryOperator
convertEnum(slang::ast::BinaryAssertionOperator op);
slangir::SequenceRepetitionKind
convertEnum(slang::ast::SequenceRepetition::Kind kind);

// Defined in FrontendTiming.cpp.

/// The time `value` (magnitude and unit) in femtoseconds.
uint64_t getFemtoseconds(slang::TimeScaleValue value);

/// The path delays `source` after the SDF `events` at `corner`, in order
/// (an annotation's `delays` are its values at `activeCorner`; Pulse events
/// change no delay), or nullopt when the result is incomplete or an increment
/// overflows (then `*overflow`, if given, is that annotation).
std::optional<llvm::SmallVector<int64_t, 12>> applySDFPathDelays(
    llvm::ArrayRef<std::optional<int64_t>> source,
    llvm::ArrayRef<PathAnnotationEvent> events, unsigned corner,
    unsigned activeCorner,
    const SDFAnnotationDatabase::DelayAnnotation **overflow = nullptr);

/// The plan from which Prepare sets a path's pulse limits at `corner` (see the
/// definition): the `source` delays, then each of the SDF `updates` in order
/// (its delay or pulse-limit fields with any explicit limits, its
/// percentages, or a LABEL's values); null when an update has no fields at
/// `corner`.
mlir::ArrayAttr buildSDFPulsePlan(mlir::Builder &builder,
                                  llvm::ArrayRef<std::optional<int64_t>> source,
                                  llvm::ArrayRef<PathAnnotationEvent> updates,
                                  unsigned corner, unsigned active);

// Defined in FrontendNodes.cpp.

/// `value` as text: a string's characters, otherwise slang's rendering with
/// exact unknown bits.
std::string formatConstant(const slang::ConstantValue &value);

/// formatConstant(value), with unknown bits flattened first when `twoState`.
std::string formatDataConstant(const slang::ConstantValue &value,
                               bool twoState);

/// Converts every slang semantic type that can occur on an elaborated AST node
/// into a concrete Slang dialect type. Aliases are represented by their own AST
/// operations while their semantic type points at the canonical target.
class SlangTypeConverter {
public:
  using SymbolReferenceBuilder =
      std::function<mlir::SymbolRefAttr(const slang::ast::Symbol &)>;

  SlangTypeConverter(mlir::MLIRContext *context,
                     SymbolReferenceBuilder buildSymbolReference,
                     bool twoState);

  mlir::Type convert(const slang::ast::Type &sourceType);

  mlir::SymbolRefAttr
  getVirtualInterfaceIdentity(const slang::ast::InstanceBodySymbol &body,
                              const slang::ast::InstanceSymbol &instance);

  mlir::ArrayAttr getEnumDomains() const;

private:
  mlir::MLIRContext *context;
  bool twoState;
  SymbolReferenceBuilder buildSymbolReference;
  llvm::DenseMap<const slang::ast::Type *, mlir::Type> cache;
  llvm::SmallVector<mlir::Attribute> enumDomains;
  llvm::SmallVector<
      std::pair<const slang::ast::InstanceBodySymbol *, mlir::SymbolRefAttr>>
      virtualInterfaceIdentities;
};

/// Exhaustive concrete visitor for the selected semantic AST. The macro expands
/// to 220 ordinary overload declarations; ASTVisitor has no generic handler to
/// fall back to in this class.
class SlangASTImporter
    : public slang::ast::ASTVisitor<SlangASTImporter,
                                    slang::ast::VisitFlags::AllGood |
                                        slang::ast::VisitFlags::Bad> {
public:
  /// The signal and the constant packed bits of it that an expression such as
  /// `bus[3:1]` selects.
  static std::optional<
      std::pair<const slang::ast::ValueExpressionBase *, uint64_t>>
  getConstantPackedBits(const slang::ast::Symbol &location,
                        const slang::ast::Expression &source);

  SlangASTImporter(
      mlir::ModuleOp module, const slang::SourceManager &sourceManager,
      const slang::ast::Compilation &compilation,
      const slang::analysis::AnalysisManager &analysisManager,
      const SDFAnnotationDatabase &sdfAnnotations, bool twoState,
      llvm::ArrayRef<slang::BufferID> compilerBuffers, bool enableUPF,
      bool collectVPIReflection,
      const llvm::SmallPtrSetImpl<const slang::ast::SystemSubroutine *>
          &userSystemTasks);

  llvm::DenseMap<const slang::ast::ClockingEventExpression *,
                 const slang::ast::TimingControl *>
      samplingClocks;
  llvm::SmallPtrSet<const slang::ast::Statement *, 8>
      recoveredDumpVarsStatements;
  llvm::SmallPtrSet<const slang::ast::Expression *, 8>
      recoveredDumpVarsExpressions;

  [[nodiscard]] bool succeeded() const { return !sawInvalidNode; }

  mlir::LogicalResult checkDPIDeclarations() const;

  /// IEEE 1800-2023 Annex E: slang keeps the optional directives only as
  /// trivia of the token that follows them. Replay them over every syntax
  /// tree in compilation order, since a directive stays in force "for all
  /// modules that follow it in the source description" until `resetall, and
  /// record the state in force at each module, interface or program.
  void collectOptionalDirectives();

  mlir::ArrayAttr getEnumDomains() const {
    return typeConverter.getEnumDomains();
  }

  void markDPIExport(const slang::ast::SubroutineSymbol &subroutine,
                     llvm::StringRef cIdentifier, bool legacy);

  // IEEE 1800-2023 35.5.3: export declarations in different scopes may use
  // one C identifier when their signatures match, and the scope active at the
  // call selects among them. Compilation::getDPIExports() keeps only the first
  // declaration per C identifier, so mark the subroutine of every other
  // export directive as well.
  void markSharedDPIExports(const slang::ast::Compilation &compilation);

  void queueImportScope(const slang::ast::Symbol &import);

  void collectScopeImports(const slang::ast::Scope &scope,
                           mlir::Operation *owner);

  mlir::LogicalResult finalizeReferences();

#define SLANG_AST_NODE(Category, Kind, CppType)                                \
  void handle(const slang::ast::CppType &node);
#include "talos/Dialect/Slang/SlangASTNodes.def"
#undef SLANG_AST_NODE

  void handle(const slang::ast::InvalidStatement &node);
  void handle(const slang::ast::InvalidExpression &node);
  void handle(const slang::ast::InvalidSymbol &node);

private:
  /// The number this type shares with every type it matches under IEEE
  /// 1800-2017 6.22.1. Matching is not an equivalence Slang exposes as a key,
  /// so representatives are collected and each new type is matched against
  /// them. Cache exact AST type pointers so all members of the same enum and
  /// repeated uses of a typedef pay for matching only once.
  int64_t matchingTypeIdentity(const slang::ast::Type &type);

  /// slang represents code it deliberately never elaborates - the unselected
  /// arm of a generate condition, the body of an uninstantiated module, an
  /// unspecialized generic class - with Invalid* placeholders, and suppresses
  /// the diagnostics that would describe them because that code is not part of
  /// the design. Such a placeholder says nothing about the design's validity;
  /// only one reached through elaborated code makes the AST unusable.
  /// Defined in FrontendNodes.cpp: only code there can instantiate it.
  template <typename Node>
  void recordInvalidNode(const Node &node, llvm::StringRef kind);

  void importReferencedSymbol(const slang::ast::Symbol &symbol);

  bool isCompilerOwned(slang::SourceLocation location) const;

  mlir::Location fileLocation(slang::SourceLocation location) const;

  mlir::Location sourceLocation(slang::SourceLocation location) const;

  std::optional<mlir::TypeAttr>
  sourceRangeAttr(slang::SourceRange range, bool useOriginalLocations = false);

  mlir::ArrayAttr macroExpansionStack(slang::SourceLocation location);

  struct ArrayQueryDimension {
    llvm::StringRef kind;
    bool unpacked;
    int64_t left = 0;
    int64_t right = 0;
    const slang::ast::Type *indexType = nullptr;
  };

  struct ArrayQueryDimensionInventory {
    llvm::SmallVector<ArrayQueryDimension, 4> unpacked;
    llvm::SmallVector<ArrayQueryDimension, 2> packed;
    bool sawAlias = false;
  };

  bool collectArrayQueryDimensions(
      const slang::ast::Type &type, ArrayQueryDimensionInventory &inventory,
      llvm::SmallPtrSetImpl<const slang::ast::Type *> &activeAliases);

  mlir::ArrayAttr getArrayQueryDimensions(const slang::ast::Type &type);

  /// Freeze every typedef layer before SlangTypeConverter canonicalizes the
  /// type. Each descriptor names the VPI semantic-child path and the ordered
  /// alias chain written at that layer. Keeping paths separate from the type
  /// payload handles aliases nested below arrays and aggregate fields without
  /// introducing executable wrapper types.
  mlir::ArrayAttr getVPITypedefLayers(const slang::ast::Type &root);

  /// Defined in FrontendNodes.cpp: only code there can instantiate it.
  template <typename Node>
  const slang::ast::Type *getUncanonicalizedSemanticType(const Node &node);

  void appendDeclaredSelections(const slang::ast::Type &source,
                                mlir::NamedAttrList &attrs);

  template <typename Node>
  slang::SourceRange getSourceRange(const Node &node) const;

  /// Defined in FrontendNodes.cpp: only code there can instantiate it.
  template <typename Node>
  std::optional<mlir::Type> getSemanticType(const Node &node);

  void appendStableTypeIdentity(
      llvm::raw_ostream &stream, const slang::ast::Type &type,
      llvm::SmallPtrSetImpl<const slang::ast::Type *> &active);

  std::string
  getStableSpecializationKey(const slang::ast::ClassType &specialization);

  llvm::ArrayRef<const slang::ast::ClassType *>
  orderedSpecializations(const slang::ast::GenericClassDefSymbol &generic);

  static const slang::ast::Scope *
  declarationScope(const slang::ast::Symbol &symbol);

  /// Gives `path`, the authored spelling of `symbol`'s path, the separators of
  /// any unnamed program it passes through, and returns the private class
  /// discriminator segment of its compiler path, or an empty string.
  std::string qualifyClassAndProgramPath(const slang::ast::Symbol &symbol,
                                         std::string &path);

  /// A symbol's compiler path, which identifies it in IR maps, and the
  /// authored spelling that user-visible output prints. They differ only by
  /// the private components of ClassPath.h.
  struct SymbolPath {
    std::string compiler;
    std::string authored;
  };

  std::string getSymbolPath(const slang::ast::Symbol &symbol);

  /// How a virtual interface selects `symbol` from the interface: its name, or
  /// its path from the interface when a generate block declares it, since other
  /// blocks may declare the same name.
  std::string getInterfaceMemberPath(const slang::ast::Symbol &symbol);

  SymbolPath getSymbolPaths(const slang::ast::Symbol &symbol);

  /// Sets `pathName` to a compiler path and, where its authored spelling
  /// differs, `displayPathName` to that spelling.
  void setSymbolPath(mlir::NamedAttrList &attrs, const SymbolPath &path,
                     mlir::StringAttr pathName,
                     mlir::StringAttr displayPathName);

  void setHierarchicalName(mlir::NamedAttrList &attrs, const SymbolPath &path);

  void addClassSpecializationName(mlir::NamedAttrList &attrs,
                                  const slang::ast::ClassType &type);

  static const slang::ast::Scope *
  getImportParent(const slang::ast::Symbol &symbol);

  mlir::StringAttr getInternalSymbolName(const slang::ast::Symbol &symbol);

  mlir::SymbolRefAttr
  getInternalSymbolReference(const slang::ast::Symbol &symbol);

  mlir::SymbolRefAttr
  getSemanticSymbolReference(const slang::ast::Symbol &symbol);

  /// The source text of `expression`, or nothing if it is not in one place.
  llvm::StringRef getSpelling(const slang::ast::Expression &expression);

  /// Defined in FrontendNodes.cpp: only code there can instantiate it.
  template <typename Op>
  void setReferencedSymbol(mlir::NamedAttrList &attrs,
                           const slang::ast::Symbol &symbol);

  const slang::ast::Scope *getCurrentScope() const;

  const slang::ast::Expression *getAssertionDefaultDisable(
      const slang::ast::ConcurrentAssertionStatement &assertion) const;

  /// The default disable a checker without its own takes from the context of
  /// its instantiation, for a formal defaulted to $inferred_disable (16.14.7,
  /// 17.2). A nested checker can take it from further out.
  const slang::ast::Expression *getInstantiationDefaultDisable() const;

  /// Defined in FrontendNodes.cpp: only code there can instantiate it.
  template <typename Op>
  void addDefaultClocking(mlir::NamedAttrList &attrs,
                          const slang::ast::Scope *scope);

  static const slang::ast::Scope *
  getProcedureAnalysisScope(const slang::ast::Symbol &symbol);

  const slang::analysis::AnalyzedProcedure *
  getAnalyzedProcedure(const slang::ast::Symbol &symbol);

  void cacheContextualAssertionClocks(const slang::ast::Symbol &symbol);

  static bool
  matchesExpandedAssertionClock(const slang::ast::TimingControl &source,
                                const slang::ast::TimingControl &resolved);

  static bool hasNamedOutermostProcessScope(const slang::ast::Symbol &symbol);

  static bool isStaticTimeZeroEquivalent(
      const slang::ast::Symbol &symbol,
      const slang::ast::ConcurrentAssertionStatement &assertion);

  const slang::ast::ClockingBlockSymbol *
  getGlobalClocking(const slang::ast::CallExpression &call);

  const slang::ast::ClockingBlockSymbol *getDefaultClockingBlock() const;

  const slang::ast::TimingControl *
  getImplicitSampledFunctionClock(const slang::ast::CallExpression &call);

  unsigned minTypMaxPhase() const;

  bool requiresClockingEventMonitor(
      const slang::ast::ClockingBlockSymbol &clocking) const;

  void addStaticClockingEventDescriptor(
      mlir::NamedAttrList &attrs,
      const slang::ast::ClockingBlockSymbol &clocking);

  void addVirtualClockingEventDescriptor(
      mlir::NamedAttrList &attrs,
      const slang::ast::ClockingBlockSymbol &clocking);

  /// Freeze the directly addressable event selected by an ordinary clocking
  /// block. Clocking-block references have void expression type in Slang;
  /// retaining the event signal separately lets executable lowering watch the
  /// actual storage while preserving the clocking block's symbol identity.
  void addStaticClockingEvent(mlir::NamedAttrList &attrs,
                              const slang::ast::ClockingBlockSymbol &clocking);

  void addStaticClockingSkew(mlir::NamedAttrList &attrs, llvm::StringRef prefix,
                             const slang::ast::ClockingSkew &skew,
                             bool defaultOneStep,
                             const slang::ast::ClockVarSymbol &clockVar);

  void addStaticClockingVariable(mlir::NamedAttrList &attrs,
                                 const slang::ast::ClockVarSymbol &clockVar);

  /// Defined in FrontendNodes.cpp: only code there can instantiate it.
  template <typename Node>
  static bool canMakeDefaultAssertionInstance(const Node &node);

  /// A constraint prototype declares no body of its own: a `pure` constraint
  /// never has one (IEEE 1800-2017 18.5.2) and an extern prototype's body is
  /// defined out of block. slang represents that absence with the
  /// InvalidConstraint placeholder and separately diagnoses the prototypes
  /// whose required body is genuinely missing, so the placeholder alone does
  /// not mean the design is ill-formed.
  static bool
  isBodylessConstraintPrototype(const slang::ast::ConstraintBlockSymbol &node);

  void setSymbolReference(mlir::NamedAttrList &attrs,
                          const slang::ast::Symbol &symbol,
                          mlir::StringAttr referenceName,
                          mlir::StringAttr pathName);

  /// A symbol reference whose path reaches user-visible output, such as the
  /// scope that %m prints. `displayPathName` carries the authored spelling.
  void setSymbolReference(mlir::NamedAttrList &attrs,
                          const slang::ast::Symbol &symbol,
                          mlir::StringAttr referenceName,
                          mlir::StringAttr pathName,
                          mlir::StringAttr displayPathName);

  /// Defined in FrontendNodes.cpp: only code there can instantiate it.
  template <typename Op>
  void addSequenceRange(mlir::NamedAttrList &attrs,
                        const slang::ast::SequenceRange &range);

  /// Defined in FrontendNodes.cpp: only code there can instantiate it.
  template <typename Op>
  void
  addRepetition(mlir::NamedAttrList &attrs,
                const std::optional<slang::ast::SequenceRepetition> &repetition,
                mlir::ArrayAttr lexicalBounds);

  /// IEEE 1800-2023 32.4.3: the value of a specparam after SDF LABEL
  /// annotation, or nullopt when the specparam is not annotated. The SDF value
  /// is in femtoseconds and is converted to the declaring scope's time unit.
  std::optional<slang::ConstantValue>
  applySpecparamAnnotation(const slang::ast::SpecparamSymbol &node,
                           const slang::ConstantValue &base, unsigned corner,
                           const PathAnnotation &annotation);

  std::optional<slang::ConstantValue>
  annotatedSpecparamValue(const slang::ast::SpecparamSymbol &node);

  llvm::DenseMap<const slang::ast::SpecparamSymbol *,
                 std::optional<slang::ConstantValue>>
      selectedSpecparamValues;

  /// The modules, tasks, functions and named blocks that IEEE 1800-2023 D.6 and
  /// D.12 list, in hierarchy order with the first top-level module first, as
  /// parent path, name and source. Named blocks come from the syntax, since
  /// slang makes no symbol for one that declares nothing.
  void forEachListedObject(
      llvm::function_ref<void(llvm::StringRef, llvm::StringRef,
                              const slang::syntax::SyntaxNode *)>
          visit);

  /// IEEE 1800-2023 D.6: $list "produces a listing of the module, task,
  /// function, or named block" given, or of the interactive scope selected at
  /// run time. The source text is only known here: the one named object's text,
  /// or the path and text of every object a scope can select.
  mlir::ArrayAttr listSource(const slang::ast::CallExpression &call);

  /// IEEE 1800-2023 D.12: the parent path and name of every listed object.
  mlir::ArrayAttr showScopesSource();

  /// The vpiDelayMode constant in force for the design element holding `symbol`
  /// (IEEE 1800-2023 E.4 to E.7).
  int32_t delayModeOf(const slang::ast::Symbol &symbol) const;

  /// IEEE 1800-2023 32.4.3: "Any expression containing one or more specparams
  /// is reevaluated when annotated to from an SDF file." Slang's evaluator
  /// reads a specparam's source value, so walk the arithmetic around one here.
  /// Null for a form this does not reevaluate.
  slang::ConstantValue
  reevaluateAnnotated(const slang::ast::Expression &expression,
                      slang::ast::EvalContext &context);

  /// A statically frozen delay or limit, with any annotated specparam in it at
  /// its annotated value.
  slang::ConstantValue evalFrozenDelay(const slang::ast::Expression &expression,
                                       slang::ast::EvalContext &context,
                                       const slang::ast::Symbol &owner);

  struct LabeledSpecparams {
    using Parameter = const slang::ast::SpecparamSymbol *;
    llvm::DenseMap<Parameter, slang::ConstantValue> overrides;
    llvm::SmallPtrSet<Parameter, 8> reevaluated;
  };

  struct DelayCornerEvaluation {
    DelayCornerEvaluation(size_t steps, unsigned depth,
                          const LabeledSpecparams &labels)
        : labels(labels), remainingSteps(steps), depthLimit(depth) {}
    llvm::DenseMap<const slang::ast::Symbol *, slang::ConstantValue>
        initializers;
    const LabeledSpecparams &labels;
    size_t remainingSteps;
    unsigned depthLimit;
  };

  /// Evaluate exact inactive numeric syntax. Slang contextually converts its
  /// active min/typ/max branch, so a differently typed inactive operand cannot
  /// be reused inside an operator without separately binding that expression.
  slang::ConstantValue delayAtCorner(const slang::ast::Expression &expression,
                                     slang::ast::EvalContext &context,
                                     unsigned corner,
                                     DelayCornerEvaluation &state,
                                     unsigned depth = 0,
                                     bool selfDetermined = false);

  struct OrderedLabel {
    const slang::ast::SpecparamSymbol *parameter;
    const PathAnnotation *annotation;
  };

  struct LabelDependencies {
    using Parameter = const slang::ast::SpecparamSymbol *;
    llvm::DenseMap<Parameter, llvm::SmallVector<Parameter, 2>> dependents;
    llvm::DenseMap<Parameter, uint16_t> fields;
    llvm::SmallVector<OrderedLabel, 4> updates;
  };

  LabelDependencies collectLabelDependencies(
      llvm::ArrayRef<const slang::ast::Expression *> expressions,
      unsigned corner, const slang::ast::SpecparamSymbol *root = nullptr);

  slang::ConstantValue
  evaluateLabelParameter(const slang::ast::SpecparamSymbol &parameter,
                         unsigned corner, const LabeledSpecparams &values,
                         bool ignoreOverride = false);

  uint16_t applyOrderedLabel(const OrderedLabel &event,
                             const LabelDependencies &dependencies,
                             unsigned corner, LabeledSpecparams &values);

  slang::ConstantValue
  evaluateOrderedTiming(const slang::ast::Expression &expression,
                        const slang::ast::Symbol &owner, unsigned corner,
                        const LabeledSpecparams &values,
                        bool selfDetermined = false, bool original = false);

  using PulseExpressions = std::array<const slang::ast::Expression *, 2>;
  llvm::DenseMap<std::pair<const slang::ast::SpecparamSymbol *, unsigned>,
                 PulseExpressions>
      boundPathPulses;

  PulseExpressions pathPulseExpressions(const slang::ast::SpecparamSymbol &node,
                                        unsigned corner);

  PulseExpressions bindPathPulse(const slang::ast::SpecparamSymbol &node,
                                 unsigned corner);

  struct PathPulseTerminals {
    const slang::ast::Symbol *source;
    const slang::ast::Symbol *destination;
  };
  llvm::DenseMap<const slang::ast::SpecparamSymbol *,
                 std::optional<PathPulseTerminals>>
      pathPulseTerminals;

  std::optional<PathPulseTerminals>
  resolvePathPulse(const slang::ast::SpecparamSymbol &node);

  struct ModulePathPulses {
    const slang::ast::SpecparamSymbol *fallback = nullptr;
    llvm::DenseMap<std::pair<llvm::StringRef, llvm::StringRef>,
                   const slang::ast::SpecparamSymbol *>
        specific;
  };
  llvm::DenseMap<const slang::ast::Scope *, ModulePathPulses> modulePathPulses;

  const slang::ast::SpecparamSymbol *
  findPathPulse(const slang::ast::TimingPathSymbol &node,
                llvm::StringRef source, llvm::StringRef destination);

  void addAuthoredPathPulse(mlir::NamedAttrList &attrs,
                            const slang::ast::SpecparamSymbol &node);

  // Defined in FrontendLateLabels.cpp.

  /// Specparams with uses that a LABEL during simulation can't change: their
  /// value is part of the compiled design there.
  struct LateLabels {
    llvm::DenseSet<const slang::ast::SpecparamSymbol *> fixed;
  };
  std::optional<LateLabels> lateLabels;
  const LateLabels &getLateLabels();
  /// Whether an annotation during simulation can reach the module of `symbol`.
  bool isLabeledLate(const slang::ast::Symbol &symbol) const;
  /// `expression` as talos/Runtime/SDFLabel.h describes it, or none.
  std::optional<std::string>
  encodeLabelExpression(const slang::ast::Expression &expression,
                        const slang::ast::Symbol &owner);
  std::optional<mlir::ArrayAttr> encodeLabelExpressions(
      llvm::ArrayRef<const slang::ast::Expression *> expressions,
      const slang::ast::Symbol &owner);
  /// Add what a LABEL during simulation needs of a specparam, and of a module
  /// path with the PATHPULSE$ `pulse` or none.
  void addLateLabel(mlir::NamedAttrList &attrs,
                    const slang::ast::SpecparamSymbol &node);
  void addLateLabels(mlir::NamedAttrList &attrs,
                     const slang::ast::TimingPathSymbol &node,
                     const slang::ast::SpecparamSymbol *pulse);

  struct OrderedPathTiming {
    SDFAnnotationDatabase::DelayVector source;
    llvm::SmallVector<PathAnnotationEvent, 4> events;
  };

  OrderedPathTiming prepareOrderedPathTiming(
      const slang::ast::TimingPathSymbol &path,
      llvm::ArrayRef<const slang::ast::Expression *> delays,
      const slang::ast::SpecparamSymbol *pulse, unsigned corner,
      uint64_t unitFs, uint64_t precisionFs,
      llvm::ArrayRef<PathAnnotationEvent> sdfEvents);

  /// IEEE 1800-2023 32.4.4: mark the connection of an input port that has an
  /// interconnect delay, or can get one during simulation. The port keeps its
  /// own net, which receives the signal through the delay.
  void addInterconnectDelay(mlir::NamedAttrList &attrs,
                            const slang::ast::InstanceSymbol &instance,
                            const slang::ast::PortSymbol &port,
                            slang::ast::ArgumentDirection direction);

  void importPrimitiveDelay(const slang::ast::TimingControl *delay,
                            const slang::ast::Symbol &symbol);

  void importPrimitiveDelay(const slang::ast::PrimitiveInstanceSymbol &node);

  void importPrimitiveDelay(const slang::ast::InstanceArraySymbol &node);

  bool addPropagationDelay(mlir::NamedAttrList &attrs,
                           const slang::ast::TimingControl *control,
                           const slang::ast::Symbol &symbol,
                           bool reflectPrimitive = false);

  bool addStaticPropagationDelay(mlir::NamedAttrList &attrs,
                                 const slang::ast::TimingControl *control,
                                 const slang::ast::Symbol &contextSymbol,
                                 bool reflectPrimitive = false);

  // IEEE 1800-2023 7.3, 7.3.2: dynamic types shall not be used in untagged
  // unions. Slang rejects the chandle and dynamically sized array members but
  // admits string, which a typedef nobody uses still declares, so every
  // semantic type is checked when it is first seen.
  void diagnoseUntaggedUnionStrings(const slang::ast::Type &sourceType);

  /// Defined in FrontendNodes.cpp: only code there can instantiate it.
  template <typename Op, typename Node>
  void addSpecificAttributes(const Node &node, mlir::NamedAttrList &attrs);

  // Parts of addSpecificAttributes, one per node kind with the most to record:

  /// The attributes of a module path.
  void addTimingPathAttributes(const slang::ast::TimingPathSymbol &node,
                               mlir::NamedAttrList &attrs);

  /// The attributes of a system timing check.
  void addSystemTimingCheckAttributes(
      const slang::ast::SystemTimingCheckSymbol &node,
      mlir::NamedAttrList &attrs);

  /// The attributes of a pulse style declaration.
  void addPulseStyleAttributes(const slang::ast::PulseStyleSymbol &node,
                               mlir::NamedAttrList &attrs);

  /// The attributes of an instance body.
  void addInstanceBodyAttributes(const slang::ast::InstanceBodySymbol &node,
                                 mlir::NamedAttrList &attrs);

  /// The attributes of a parameter.
  void addParameterAttributes(const slang::ast::ParameterSymbol &node,
                              mlir::NamedAttrList &attrs,
                              mlir::OperationName operationName);

  /// The attributes of a member access expression.
  void addMemberAccessAttributes(const slang::ast::MemberAccessExpression &node,
                                 mlir::NamedAttrList &attrs);

  /// The attributes of a call expression.
  void addCallAttributes(const slang::ast::CallExpression &node,
                         mlir::NamedAttrList &attrs,
                         mlir::OperationName operationName);

  /// The attributes of an instance.
  void addInstanceAttributes(const slang::ast::InstanceSymbol &node,
                             mlir::NamedAttrList &attrs,
                             mlir::OperationName operationName);

  /// The attributes of a net.
  void addNetAttributes(const slang::ast::NetSymbol &node,
                        mlir::NamedAttrList &attrs,
                        mlir::OperationName operationName);

  /// The attributes of a disable statement.
  void addDisableAttributes(const slang::ast::DisableStatement &node,
                            mlir::NamedAttrList &attrs,
                            mlir::OperationName operationName);

  /// The attributes of a checker instance.
  void
  addCheckerInstanceAttributes(const slang::ast::CheckerInstanceSymbol &node,
                               mlir::NamedAttrList &attrs,
                               mlir::OperationName operationName);

  /// The attributes of a class type.
  void addClassTypeAttributes(const slang::ast::ClassType &node,
                              mlir::NamedAttrList &attrs,
                              mlir::OperationName operationName);

  /// The attributes of a covergroup type.
  void addCovergroupTypeAttributes(const slang::ast::CovergroupType &node,
                                   mlir::NamedAttrList &attrs,
                                   mlir::OperationName operationName);

  /// The attributes of a coverage bin.
  void addCoverageBinAttributes(const slang::ast::CoverageBinSymbol &node,
                                mlir::NamedAttrList &attrs,
                                mlir::OperationName operationName);

  /// The attributes of an assertion instance expression.
  void addAssertionInstanceAttributes(
      const slang::ast::AssertionInstanceExpression &node,
      mlir::NamedAttrList &attrs, mlir::OperationName operationName);

  const slang::ast::CoverCrossSymbol *getCurrentCoverCross() const;

  void importCoverageOption(const slang::ast::CoverageOptionSetter &setter,
                            const slang::ast::Symbol &owner,
                            slangir::CoverageOptionOwnerKind ownerKind);

  using OriginalParameterMap =
      llvm::DenseMap<const slang::ast::Symbol *, mlir::FlatSymbolRefAttr>;

  OriginalParameterMap originalParameterMap(const slang::ast::Scope &scope);

  mlir::NamedAttrList originalSourceAttributes(slang::SourceRange range);

  struct OriginalValueName {
    enum Kind { Unavailable, Parameter, Formal, Bound };
    Kind kind;
    mlir::FlatSymbolRefAttr symbol;
    OriginalValueName(mlir::FlatSymbolRefAttr parameter)
        : kind(parameter ? Parameter : Unavailable), symbol(parameter) {}
    OriginalValueName(Kind kind, mlir::FlatSymbolRefAttr symbol = {})
        : kind(kind), symbol(symbol) {}
    explicit operator bool() const { return kind != Unavailable; }
  };
  using OriginalValueReference =
      llvm::function_ref<OriginalValueName(const slang::syntax::NameSyntax &)>;

  bool canImportOriginalValueExpression(const slang::syntax::SyntaxNode &syntax,
                                        OriginalValueReference valueReference,
                                        bool let = false,
                                        bool allowReal = false);

  void importOriginalValueExpression(const slang::syntax::SyntaxNode &syntax,
                                     const slang::ast::ASTContext &context,
                                     OriginalValueReference valueReference,
                                     bool let = false);

  bool importLetSource(const slang::syntax::ExpressionSyntax &syntax,
                       const slang::ast::ASTContext &context, bool defaultExpr);

  struct LexicalAssertionFormal {
    const slang::ast::AssertionPortSymbol *formal;
    slang::SourceRange range;
  };
  using LexicalAssertionFormals =
      llvm::DenseMap<const slang::ast::SimpleAssertionExpr *,
                     LexicalAssertionFormal>;
  struct LexicalAssertionTiming {
    struct Concatenation {
      llvm::SmallVector<mlir::ArrayAttr> bounds;
      slang::SourceRange source;
    };
    llvm::DenseMap<const slang::ast::SequenceConcatExpr *, Concatenation>
        delays;
    llvm::DenseMap<const slang::ast::AssertionExpr *, mlir::ArrayAttr> ranges;
    llvm::SmallPtrSet<const slang::ast::InvalidAssertionExpr *, 4> recovered;
  };

  void importLexicalAssertionFormal(LexicalAssertionFormal reference);

  /// Defined in FrontendSourceSyntax.cpp, which instantiates it for
  /// SequenceExprSyntax and PropertySpecSyntax.
  template <typename Syntax>
  void importLexicalAssertionBody(const Syntax &syntax,
                                  const slang::ast::ASTContext &context,
                                  bool onlyWrittenBounds);

  // Bind literal syntax only. References preserve their exact declaration;
  // operators preserve their original operand tree without evaluating any
  // generic parameter or replacing an overridden default with its initializer.
  void importOriginalParameterDefault(
      const slang::ast::ParameterSymbolBase &parameter,
      const OriginalParameterMap &parameters);

  void importSourceParameterActuals(const slang::ast::InstanceBodySymbol &body);

  void importSourceDeclaredType(const slang::ast::DeclaredType &declared,
                                const slang::ast::Symbol &symbol,
                                const OriginalParameterMap &types);

  llvm::DenseMap<const slang::ast::Symbol *, const slang::ast::Symbol *>
      sourceClassDefinitions;
  llvm::DenseMap<
      std::pair<const slang::ast::Symbol *, const slang::syntax::SyntaxNode *>,
      const slang::ast::Symbol *>
      nestedSourceClasses;
  llvm::DenseMap<const slang::ast::Symbol *, SymbolPath> sourceClassPaths;
  llvm::DenseMap<const slang::ast::Symbol *, const slang::ast::ClassType *>
      sourceClassSyntaxOwners;

  const slang::ast::Symbol &
  sourceClassDefinition(const slang::ast::Symbol &symbol) const;

  SymbolPath sourceClassPath(const slang::ast::Symbol &symbol);

  /// The path of a member of a source class definition.
  SymbolPath sourceClassMemberPath(const slang::ast::Symbol &definition,
                                   std::string_view member);

  void importSourceNestedClass(const slang::ast::Symbol &definition,
                               const slang::ast::Symbol &member);

  void importSourceClassDataMember(const slang::ast::Symbol &member,
                                   const slang::ast::Symbol &definition,
                                   const OriginalParameterMap &types);

  void importSourceClassExtends(const slang::ast::Symbol &definition,
                                const slang::ast::ClassType &source);

  void importSourceClassConstraint(
      const slang::ast::ConstraintBlockSymbol &constraint,
      const slang::ast::Symbol &definition);

  /// Defined in FrontendSourceClasses.cpp: only code there can instantiate it.
  template <typename Method>
  void importSourceClassMethod(const Method &method,
                               const slang::ast::Symbol &definition);

  // The invalid specialization supplies source declaration identity and syntax
  // only. Never bind its signatures, bodies, parameter types, or values.
  void
  importSourceClassMembers(const slang::ast::GenericClassDefSymbol &definition);

  void importSourceClassMembers(const slang::ast::Symbol &definition,
                                const slang::ast::ClassType &source);

  // The modport prototype a call to an interface subroutine goes through, if
  // any. Slang's lookup forwards a prototype straight to its subroutine, so the
  // call only records the prototype's modport in its receiver or its syntax.
  const slang::ast::MethodPrototypeSymbol *
  findModportPrototype(const slang::ast::CallExpression &call,
                       const slang::ast::SubroutineSymbol &subroutine) const;

  // IEEE 1800-2023 25.7: when both a modport prototype and the declaration
  // specify a default for an argument, the call uses the prototype's. Returns
  // the call with those defaults bound, or null when it uses none of them.
  const slang::ast::CallExpression *
  withModportPrototypeDefaults(const slang::ast::CallExpression &call);

  void appendVPIAttributes(
      std::span<const slang::ast::AttributeSymbol *const> source,
      llvm::SmallVectorImpl<mlir::Attribute> &result,
      bool onDefinition = false);

  /// Defined in FrontendNodes.cpp: only code there can instantiate it.
  template <typename Op, typename Node>
  void importNode(const Node &node, bool assertionLocalDeclaration = false);

  slangir::PortConnectionKind
  getConnectionProvenance(const slang::ast::InstanceSymbol &instance,
                          const slang::ast::PortConnection &connection,
                          const slang::ast::Symbol &externalPort,
                          size_t resolvedOrdinal);

  void importPortConnections(const slang::ast::InstanceSymbol &instance);

  // Slang analyzes one body per equivalent instance. Descendants of a skipped
  // body may have no canonical-body pointer of their own. Follow the lexical
  // path through the ancestor's canonical copy to find their driver facts.
  const slang::ast::Scope *
  analyzedPortScope(const slang::ast::Scope &scope) const;

  bool isPortCoercedToInOut(const slang::ast::InstanceSymbol &instance,
                            const slang::ast::PortConnection &connection,
                            const slang::ast::PortSymbol &port,
                            bool &drivenOnlyByInput) const;

  struct PendingReference {
    mlir::Operation *operation;
    const slang::ast::Symbol *target;
    mlir::StringAttr attributeName;
    std::optional<size_t> dimension = std::nullopt;
  };

  struct PendingReferenceSeed {
    const slang::ast::Symbol *target;
    mlir::StringAttr attributeName;
    std::optional<size_t> dimension = std::nullopt;
  };

  struct PendingReferenceArray {
    mlir::Operation *operation;
    llvm::SmallVector<const slang::ast::Symbol *, 4> targets;
    mlir::StringAttr attributeName;
  };

  struct PendingReferenceArraySeed {
    llvm::SmallVector<const slang::ast::Symbol *, 4> targets;
    mlir::StringAttr attributeName;
  };

  struct OptionalDirectiveState {
    int32_t delayMode = 1; // vpiDelayModeNone
    std::optional<double> decayTime;
    std::optional<int32_t> triregStrength;
  };
  llvm::DenseMap<const slang::syntax::SyntaxNode *, OptionalDirectiveState>
      optionalDirectives;
  llvm::DenseMap<
      std::pair<const slang::ast::Scope *, const slang::syntax::SyntaxNode *>,
      const slang::ast::LocalAssertionVarSymbol *>
      assertionLocalSources;

  mlir::OpBuilder builder;
  mlir::Block &moduleBody;
  const slang::SourceManager &sourceManager;
  const slang::ast::Compilation &compilation;
  const slang::analysis::AnalysisManager &analysisManager;
  mutable llvm::DenseMap<const slang::ast::Scope *, const slang::ast::Scope *>
      analyzedPortScopes;
  const SDFAnnotationDatabase &sdfAnnotations;
  bool twoState;
  // Synthesized packages have no user-authored coverage obligations. Track
  // actual source buffers so a user's file name can never trigger exclusion.
  llvm::ArrayRef<slang::BufferID> compilerBuffers;
  bool enableUPF;
  bool collectVPIReflection;
  const llvm::SmallPtrSetImpl<const slang::ast::SystemSubroutine *>
      &userSystemTasks;
  SlangTypeConverter typeConverter;
  // Type conversion caches source type pointers; keep projected types alive
  // throughout import, including repeated references to one declared type.
  slang::BumpAllocator selectionTypeAllocator;
  llvm::DenseMap<const slang::ast::Type *,
                 std::pair<mlir::ArrayAttr, mlir::DenseBoolArrayAttr>>
      declaredSelectionsCache;
  /// Slang prints an integer one whole-value shift per digit, which is
  /// quadratic in its width, and a wide parameter folds at every reference to
  /// it. Spell each distinct wide value once.
  mlir::StringAttr getFoldedIntegerString(const slang::SVInt &value);
  /// Exact bits, width and signedness of a wide integer, to its spelling.
  llvm::StringMap<mlir::StringAttr> wideIntegerStrings;
  llvm::DenseMap<const slang::ast::SystemSubroutine *, bool> builtinMethodCache;
  llvm::DenseMap<const slang::ast::Type *, mlir::ArrayAttr>
      arrayQueryDimensionCache;
  llvm::DenseMap<const slang::ast::Type *, mlir::ArrayAttr>
      vpiTypedefLayerCache;
  llvm::DenseMap<const slang::ast::Symbol *, SymbolPath> resolvedSymbolPaths;
  llvm::DenseMap<const slang::ast::CompilationUnitSymbol *, uint32_t>
      compilationUnitOrdinals;
  llvm::StringSet<> ambiguousUnitClassNames;
  llvm::DenseMap<const slang::ast::GenericClassDefSymbol *,
                 llvm::SmallVector<const slang::ast::ClassType *, 4>>
      classSpecializations;
  llvm::DenseMap<const slang::ast::ClassType *, uint32_t>
      specializationOrdinals;
  llvm::StringMap<const slang::ast::Symbol *> claimedDeclarationPaths;
  llvm::DenseMap<const slang::ast::Symbol *, mlir::StringAttr>
      internalSymbolNames;
  llvm::DenseMap<const slang::ast::Symbol *, llvm::SmallVector<std::string, 8>>
      emittedSymbolPaths;
  struct AssertionClock {
    const slang::ast::TimingControl *event = nullptr;
    bool contextual = false;
    bool inferred = false;
  };
  struct ImportedAssertionClock {
    const slang::ast::TimingControl *event;
    mlir::Operation *exact = nullptr;
    mlir::Operation *expanded = nullptr;
  };
  const slang::ast::ProceduralBlockSymbol *currentAssertionProcedure = nullptr;
  ImportedAssertionClock *activeAssertionClock = nullptr;
  const slang::ast::AssertionInstanceDetails *assertionDefaults = nullptr;
  const slang::ast::Scope *lexicalAssertionScope = nullptr;
  const LexicalAssertionFormals *lexicalAssertionFormals = nullptr;
  const LexicalAssertionTiming *lexicalAssertionTiming = nullptr;
  llvm::DenseMap<const slang::ast::ConcurrentAssertionStatement *,
                 AssertionClock>
      assertionClocks;
  struct ExternalAssertionEvent {
    mlir::Operation *block = nullptr;
    mlir::Operation *context = nullptr;
  };
  llvm::DenseMap<const slang::ast::TimingControl *, ExternalAssertionEvent>
      externalAssertionEvents;
  llvm::SmallPtrSet<const slang::ast::TimingControl *, 8>
      checkerProcedureClocks;
  llvm::SmallVector<
      std::pair<mlir::Operation *, const slang::ast::TimingControl *>>
      deferredAssertionClocks;
  llvm::DenseMap<const slang::ast::ConcurrentAssertionStatement *,
                 const slang::ast::TimingControl *>
      contextualAssertionClocks;
  llvm::SmallPtrSet<const slang::ast::ConcurrentAssertionStatement *, 16>
      proceduralAssertions;
  llvm::SmallPtrSet<const slang::ast::ConcurrentAssertionStatement *, 16>
      proceduralAssertionsStartingOnCurrentClock;
  llvm::SmallPtrSet<const slang::ast::Scope *, 16> indexedAnalysisScopes;
  llvm::DenseMap<const slang::ast::Symbol *,
                 const slang::analysis::AnalyzedProcedure *>
      analyzedProcedures;
  llvm::SmallPtrSet<const slang::ast::Symbol *, 16> analyzedAssertionProcedures;
  llvm::DenseMap<const slang::ast::Symbol *, mlir::Operation *>
      emittedSymbolOperations;
  // Calls rebuilt with modport prototype defaults, and those defaults. The
  // elements must stay put while the import holds pointers to them.
  std::deque<llvm::SmallVector<const slang::ast::Expression *>>
      modportCallArguments;
  std::deque<slang::ast::CallExpression> modportCalls;
  llvm::SmallPtrSet<const slang::ast::Expression *, 8> modportDefaultArguments;
  llvm::SmallPtrSet<const slang::ast::Type *, 16> checkedUnionTypes;
  llvm::DenseMap<const slang::syntax::SyntaxNode *,
                 llvm::SmallVector<mlir::Operation *, 1>>
      dpiExportOperationsBySyntax;
  bool dpiExportSyntaxIndexBuilt = false;
  bool hasDPIImports = false;
  llvm::SmallVector<std::string, 8> currentSymbolPath;
  llvm::SmallVector<const slang::ast::Scope *, 8> currentScopes;
  /// Two-state compiles: the operands whose x and z bits are a wildcard
  /// pattern rather than data, marked by the operation that reads them.
  llvm::SmallPtrSet<const slang::ast::Expression *, 8> twoStatePatternOperands;
  /// The indices of queues, dynamic and associative arrays. Slang checks no
  /// bounds there and leaves them unevaluated.
  llvm::SmallPtrSet<const slang::ast::Expression *, 8> containerIndices;
  llvm::SmallVector<const slang::ast::Symbol *, 4> currentProcedures;
  unsigned assertionContextDepth = 0;
  llvm::SmallPtrSet<const slang::ast::TimingControl *, 4>
      synchronousDriveCycles;
  llvm::SmallVector<PendingReference, 0> pendingReferences;
  llvm::SmallVector<PendingReferenceArray, 0> pendingReferenceArrays;
  llvm::SmallVector<std::pair<const slang::ast::Scope *, mlir::Operation *>, 0>
      importScopesForVPI;
  llvm::SmallPtrSet<const slang::ast::Scope *, 8> queuedImportScopes;
  llvm::SmallVector<const slang::ast::Symbol *, 0> semanticDependencies;
  llvm::DenseMap<mlir::SymbolRefAttr, const slang::ast::SubroutineSymbol *>
      deferredBoundFunctions;
  llvm::SmallVector<PendingReferenceSeed, 2> currentPendingReferences;
  llvm::SmallVector<PendingReferenceArraySeed, 2> currentPendingReferenceArrays;
  llvm::DenseMap<const slang::ast::Type *, int64_t> matchingTypeIdentities;
  llvm::DenseMap<const slang::ast::EnumType *, int64_t> enumTypeIdentities;
  llvm::SmallVector<const slang::ast::Type *, 4> matchingTypeRepresentatives;
  llvm::DenseMap<std::pair<uint32_t, size_t>, uint32_t> assocReadSites;
  int64_t nextNodeId = 0;
  uint64_t nextAnonymousSymbolId = 0;
  uint64_t nextShadowedSymbolId = 0;
  uint64_t nextInternalSymbolId = 0;
  bool sawInvalidNode = false;
};

template <typename Node>
slang::SourceRange SlangASTImporter::getSourceRange(const Node &node) const {
  if constexpr (requires { node.sourceRange; }) {
    return node.sourceRange;
  } else if constexpr (std::derived_from<Node, slang::ast::Symbol>) {
    if (const auto *syntax = node.getSyntax())
      return syntax->sourceRange();
    return {node.location, node.location};
  } else if constexpr (requires { node.syntax; }) {
    if (node.syntax)
      return node.syntax->sourceRange();
    return {};
  } else {
    return {};
  }
}

} // namespace talos::frontend

#endif // TALOS_LIB_FRONTEND_SLANGASTIMPORTER_H
