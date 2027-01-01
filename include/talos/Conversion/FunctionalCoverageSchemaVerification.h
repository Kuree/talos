//===- FunctionalCoverageSchemaVerification.h -----------------*- C++ -*-===//
//
// Dedicated pre-backend validation of typed functional-coverage IR against
// the embedded schema. This deliberately does not run from core op
// verifiers: structural IR remains independently constructible and schema
// parsing happens once at the backend boundary.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_CONVERSION_FUNCTIONALCOVERAGESCHEMAVERIFICATION_H
#define TALOS_CONVERSION_FUNCTIONALCOVERAGESCHEMAVERIFICATION_H

#include "talos/Coverage/CoverageDatabase.h"
#include "talos/Dialect/Simulation/SimulationDesignOps.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/SymbolTable.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"

#include <array>

namespace talos {

inline mlir::LogicalResult
verifyFunctionalCoverageSchemaBeforeBackend(mlir::ModuleOp module) {
  bool hasTypedFunctionalOperation = false;
  module.walk([&](mlir::Operation *op) {
    hasTypedFunctionalOperation |= mlir::isa<
        sim::SimCovergroupCreateOp, sim::SimCovergroupPrepareOp,
        sim::SimCovergroupCandidatesOp, sim::SimCovergroupBindWithOp,
        sim::SimCovergroupReleasePreparationOp, sim::SimCovergroupFormalReadOp,
        sim::SimCovergroupSampleOp, sim::SimCovergroupStartOp,
        sim::SimCovergroupStopOp, sim::SimCovergroupSetIntegerOptionOp,
        sim::SimCovergroupGetIntegerOptionOp,
        sim::SimCovergroupSetStringOptionOp,
        sim::SimCovergroupOptionReferenceOp,
        sim::SimCovergroupTypeOptionReferenceOp,
        sim::SimCovergroupInstanceQueryOp, sim::SimCovergroupTypeQueryOp>(op);
  });
  if (!hasTypedFunctionalOperation)
    return mlir::success();

  auto blob = runtime::get<runtime::CoverageSchemaBlob>(module);
  if (!blob)
    return module.emitError(
        "typed functional coverage requires an embedded coverage "
        "schema");
  llvm::ArrayRef<int8_t> signedBytes = blob.asArrayRef();
  coverage::Database schema;
  coverage::Diagnostic diagnostic;
  coverage::Status status =
      coverage::parse(reinterpret_cast<const uint8_t *>(signedBytes.data()),
                      signedBytes.size(), schema, {}, &diagnostic);
  if (status != coverage::Status::Ok)
    return module.emitError()
           << "cannot parse embedded coverage schema: "
           << coverage::statusName(status)
           << (diagnostic.field ? " at field " : "")
           << (diagnostic.field ? diagnostic.field : "")
           << (diagnostic.detail.empty() ? "" : ": ") << diagnostic.detail;

  llvm::DenseMap<uint64_t, const coverage::FunctionalItem *> items;
  llvm::DenseMap<uint64_t, const coverage::FunctionalBin *> bins;
  llvm::DenseMap<uint64_t, const coverage::FunctionalValueSet *> valueSets;
  llvm::DenseMap<uint64_t, const coverage::CrossSelectorNode *> selectors;
  llvm::DenseMap<uint64_t, const coverage::FunctionalFormal *> formals;
  llvm::DenseSet<uint64_t> types;
  llvm::DenseMap<uint64_t, uint64_t> typeBases;
  for (const auto &entry : schema.functionalTypes) {
    types.insert(entry.id);
    typeBases.try_emplace(entry.id, entry.base);
  }
  for (const auto &entry : schema.functionalItems)
    items.try_emplace(entry.id, &entry);
  for (const auto &entry : schema.functionalBins)
    bins.try_emplace(entry.id, &entry);
  for (const auto &entry : schema.functionalValueSets)
    valueSets.try_emplace(entry.id, &entry);
  for (const auto &entry : schema.crossSelectorNodes)
    selectors.try_emplace(entry.id, &entry);
  for (const auto &entry : schema.functionalFormals)
    formals.try_emplace(entry.id, &entry);

  auto ownerType = [&](const coverage::FunctionalExpression &expression) {
    switch (expression.ownerKind) {
    case coverage::FunctionalExpressionOwnerKind::Type:
      return expression.owner;
    case coverage::FunctionalExpressionOwnerKind::Item: {
      auto found = items.find(expression.owner);
      return found == items.end() ? uint64_t{0} : found->second->type;
    }
    case coverage::FunctionalExpressionOwnerKind::Bin: {
      auto found = bins.find(expression.owner);
      if (found == bins.end())
        return uint64_t{0};
      auto item = items.find(found->second->item);
      return item == items.end() ? uint64_t{0} : item->second->type;
    }
    case coverage::FunctionalExpressionOwnerKind::ValueSet: {
      auto found = valueSets.find(expression.owner);
      if (found == valueSets.end())
        return uint64_t{0};
      auto item = items.find(found->second->item);
      return item == items.end() ? uint64_t{0} : item->second->type;
    }
    case coverage::FunctionalExpressionOwnerKind::Formal: {
      auto found = formals.find(expression.owner);
      return found == formals.end() ? uint64_t{0} : found->second->type;
    }
    case coverage::FunctionalExpressionOwnerKind::Selector: {
      auto found = selectors.find(expression.owner);
      if (found == selectors.end())
        return uint64_t{0};
      auto item = items.find(found->second->cross);
      return item == items.end() ? uint64_t{0} : item->second->type;
    }
    }
    return uint64_t{0};
  };
  llvm::DenseMap<uint64_t, const coverage::FunctionalClassType *> classTypes;
  for (const auto &type : schema.functionalClassTypes)
    classTypes.try_emplace(type.id, &type);
  llvm::DenseMap<uint64_t, const coverage::FunctionalVirtualInterfaceType *>
      virtualTypes;
  llvm::DenseSet<uint64_t> interfaceTypes;
  for (const auto &type : schema.functionalVirtualInterfaceTypes) {
    virtualTypes.try_emplace(type.id, &type);
    interfaceTypes.insert(type.interfaceType);
  }
  mlir::SymbolTableCollection nominalSymbols;
  llvm::DenseMap<std::pair<mlir::Operation *, mlir::Type>, uint64_t>
      nominalTypeIDs;
  llvm::DenseMap<mlir::Type, uint64_t> storageTypeIDs;
  llvm::DenseMap<mlir::StringAttr, uint64_t> interfaceTypeIDs;
  auto interfaceTypeID = [&](mlir::StringAttr name) {
    auto [entry, fresh] = interfaceTypeIDs.try_emplace(name, 0);
    if (fresh)
      entry->second =
          sim::getStableStorageTypeID(sim::VirtualInterfaceType::get(
              module.getContext(), name,
              mlir::StringAttr::get(module.getContext(), "")));
    return entry->second;
  };
  auto storageTypeMatches = [&](mlir::Type type, uint64_t expected,
                                mlir::Operation *use) {
    if (auto path = mlir::dyn_cast<sim::ReferencePathType>(type))
      type = path.getElementType();
    if (!expected)
      return true;
    if (auto handle = mlir::dyn_cast<sim::CovergroupHandleType>(type)) {
      auto [identity, fresh] = nominalTypeIDs.try_emplace(
          {use->getParentOfType<sim::SimDesignOp>(), type}, 0);
      if (fresh)
        if (auto declaration =
                nominalSymbols
                    .lookupNearestSymbolFrom<sim::SimCovergroupDeclOp>(
                        use, handle.getCovergroupName()))
          identity->second = declaration.getSchemaType();
      return identity->second == expected;
    }
    auto [entry, inserted] = storageTypeIDs.try_emplace(type, 0);
    if (inserted)
      entry->second = sim::getStableStorageTypeID(type);
    if (entry->second != expected)
      return false;
    if (auto handle = mlir::dyn_cast<sim::VirtualInterfaceType>(type)) {
      auto found = virtualTypes.find(expected);
      return found != virtualTypes.end() &&
             found->second->interfaceType ==
                 interfaceTypeID(handle.getInterfaceName());
    }
    if (auto handle = mlir::dyn_cast<sim::ClassHandleType>(type)) {
      auto found = classTypes.find(expected);
      if (found == classTypes.end())
        return false;
      mlir::Operation *scope = use->getParentOfType<sim::SimDesignOp>();
      auto [identity, fresh] = nominalTypeIDs.try_emplace({scope, type}, 0);
      if (fresh)
        if (auto declaration =
                nominalSymbols.lookupNearestSymbolFrom<sim::SimClassDeclOp>(
                    use, handle.getClassName()))
          identity->second = declaration.getId();
      return identity->second == found->second->classType;
    }
    return true;
  };
  llvm::DenseMap<mlir::Type, std::optional<uint64_t>> aggregateSpans;
  auto valueMatches = [&](mlir::Type type,
                          coverage::FunctionalExpressionResultKind kind,
                          uint32_t width, uint32_t flags = 0) {
    if (auto path = mlir::dyn_cast<sim::ReferencePathType>(type)) {
      if (kind != coverage::FunctionalExpressionResultKind::Aggregate)
        return false;
      type = path.getElementType();
    }
    switch (kind) {
    case coverage::FunctionalExpressionResultKind::Aggregate: {
      if (!sim::isAggregateType(type) || sim::getPackedScalarType(type))
        return false;
      auto [entry, inserted] = aggregateSpans.try_emplace(type);
      if (inserted)
        entry->second = sim::getProvenanceSpan(type);
      return entry->second == width;
    }
    case coverage::FunctionalExpressionResultKind::Boolean:
      return type.isSignlessInteger(1);
    case coverage::FunctionalExpressionResultKind::Integral:
      if (std::optional<unsigned> packedWidth = sim::getPackedWidth(type))
        return *packedWidth == width;
      return false;
    case coverage::FunctionalExpressionResultKind::Real:
      return type.isF64();
    case coverage::FunctionalExpressionResultKind::ShortReal:
      return type.isF32();
    case coverage::FunctionalExpressionResultKind::String:
      return mlir::isa<sim::StringType>(type);
    case coverage::FunctionalExpressionResultKind::ClassHandle:
      return mlir::isa<sim::ClassHandleType>(type) && width == 0;
    case coverage::FunctionalExpressionResultKind::Chandle:
      return mlir::isa<sim::ChandleType>(type) && width == 0;
    case coverage::FunctionalExpressionResultKind::Event:
      return mlir::isa<sim::EventType>(type) && width == 0;
    case coverage::FunctionalExpressionResultKind::Covergroup:
      return mlir::isa<sim::CovergroupHandleType>(type) && width == 0;
    case coverage::FunctionalExpressionResultKind::Process:
      return mlir::isa<sim::ProcessType>(type) && width == 0;
    case coverage::FunctionalExpressionResultKind::VirtualInterface:
      return mlir::isa<sim::VirtualInterfaceType>(type) && width == 0;
    case coverage::FunctionalExpressionResultKind::Semaphore:
      return mlir::isa<sim::SemaphoreType>(type) && width == 0;
    case coverage::FunctionalExpressionResultKind::Mailbox:
      return mlir::isa<sim::MailboxType>(type) && width == 0;
    case coverage::FunctionalExpressionResultKind::Container:
      return mlir::isa<sim::DynamicArrayType, sim::QueueType,
                       sim::AssocArrayType>(type);
    case coverage::FunctionalExpressionResultKind::TupleQueue: {
      auto queue = mlir::dyn_cast<sim::QueueType>(type);
      return queue && queue.getBound() == 0 &&
             mlir::isa<sim::UnpackedStructType>(queue.getElementType());
    }
    case coverage::FunctionalExpressionResultKind::Set: {
      mlir::Type element;
      if (auto array = mlir::dyn_cast<sim::DynamicArrayType>(type))
        element = array.getElementType();
      else if (auto queue = mlir::dyn_cast<sim::QueueType>(type))
        element = queue.getElementType();
      if (!element)
        return false;
      if (auto real = mlir::dyn_cast<mlir::FloatType>(element))
        return (real.getWidth() == 32 || real.getWidth() == 64) &&
               real.getWidth() == width && flags == 0;
      mlir::Type scalar = sim::getPackedScalarType(element);
      if (std::optional<unsigned> elementWidth = sim::getPackedWidth(scalar)) {
        const bool fourState = mlir::isa<sim::LogicType>(scalar);
        const bool expectedFourState =
            flags & coverage::FunctionalExpressionSetElementFourState;
        return *elementWidth == width && fourState == expectedFourState;
      }
      return false;
    }
    case coverage::FunctionalExpressionResultKind::TupleSet:
      return true;
    }
    return false;
  };
  auto referenceElement = [](mlir::Type type) -> mlir::Type {
    if (auto ref = mlir::dyn_cast<sim::RefType>(type))
      return ref.getElementType();
    if (auto ref = mlir::dyn_cast<sim::ManagedRefType>(type))
      return ref.getElementType();
    if (auto ref = mlir::dyn_cast<sim::ArgumentRefType>(type))
      return ref.getElementType();
    return {};
  };
  auto declarationType = [&](mlir::Operation *op,
                             sim::CovergroupHandleType handle) {
    auto reference = handle.getCovergroupName();
    auto declaration =
        nominalSymbols.lookupNearestSymbolFrom<sim::SimCovergroupDeclOp>(
            op, reference);
    return declaration ? declaration.getSchemaType() : uint64_t{0};
  };
  auto verifyQueryItem = [&](mlir::Operation *operation, uint64_t type,
                             int64_t rawItem) -> mlir::LogicalResult {
    if (!types.contains(type)) {
      operation->emitError(
          "declaration schema type is absent from the embedded "
          "functional schema");
      return mlir::failure();
    }
    if (!rawItem)
      return mlir::success();
    auto found = items.find(static_cast<uint64_t>(rawItem));
    if (found == items.end() || found->second->type != type) {
      operation->emitError(
          "has a nonexistent or wrong-owner functional item ID");
      return mlir::failure();
    }
    return mlir::success();
  };

  llvm::DenseMap<uint64_t,
                 llvm::SmallVector<const coverage::FunctionalFormal *>>
      constructorFormalsByType;
  for (const coverage::FunctionalFormal &formal : schema.functionalFormals)
    if (formal.kind == coverage::FunctionalFormalKind::Constructor)
      constructorFormalsByType[formal.type].push_back(&formal);

  using Phase = coverage::FunctionalExpressionEvaluationPhase;
  llvm::DenseMap<uint64_t,
                 llvm::SmallVector<const coverage::FunctionalExpression *>>
      constructorExpressionsByType;
  llvm::DenseMap<uint64_t,
                 llvm::SmallVector<const coverage::FunctionalExpression *>>
      sampleExpressionsByType;
  for (const coverage::FunctionalExpression &expression :
       schema.functionalExpressions) {
    uint64_t type = ownerType(expression);
    if (expression.evaluationPhase == Phase::Constructor ||
        expression.evaluationPhase == Phase::Option)
      constructorExpressionsByType[type].push_back(&expression);
    else if (expression.evaluationPhase == Phase::Sample)
      sampleExpressionsByType[type].push_back(&expression);
  }
  auto sortExpressions = [](auto &map, bool phaseOrdered) {
    for (auto &entry : map) {
      // The codec validates dense ordinals within each phase. Place pointers
      // directly in that order, using fixed-size phase counts rather than a
      // comparison sort or an allocation indexed by an unvalidated ordinal.
      std::array<size_t, 5> counts{}, offsets{};
      for (const auto *row : entry.second)
        ++counts[phaseOrdered ? static_cast<size_t>(row->evaluationPhase) : 0];
      for (size_t phase = 1; phase != counts.size(); ++phase)
        offsets[phase] = offsets[phase - 1] + counts[phase - 1];
      auto ordered = entry.second;
      for (const auto *row : entry.second) {
        size_t phase =
            phaseOrdered ? static_cast<size_t>(row->evaluationPhase) : 0;
        ordered[offsets[phase] + row->resultOrdinal] = row;
      }
      entry.second = std::move(ordered);
    }
  };
  sortExpressions(constructorExpressionsByType, true);
  sortExpressions(sampleExpressionsByType, false);

  auto verifyExpressionBatch =
      [&](mlir::Operation *operation, llvm::ArrayRef<int64_t> rawIDs,
          mlir::ValueRange values, uint64_t type, Phase phase,
          llvm::StringRef label,
          bool primitive = false) -> mlir::LogicalResult {
    const auto &byType = phase == Phase::Constructor
                             ? constructorExpressionsByType
                             : sampleExpressionsByType;
    auto foundExpected = byType.find(type);
    llvm::ArrayRef<const coverage::FunctionalExpression *> expected =
        foundExpected == byType.end()
            ? llvm::ArrayRef<const coverage::FunctionalExpression *>{}
            : llvm::ArrayRef<const coverage::FunctionalExpression *>(
                  foundExpected->second);
    size_t supplied = 0;
    for (const coverage::FunctionalExpression *expression : expected) {
      if (primitive &&
          expression->role ==
              coverage::FunctionalExpressionRole::SelectorWith &&
          expression->resultKind ==
              coverage::FunctionalExpressionResultKind::TupleQueue)
        continue;
      bool isDefault =
          expression->role == coverage::FunctionalExpressionRole::FormalDefault;
      bool present = supplied < rawIDs.size() && rawIDs[supplied] > 0 &&
                     static_cast<uint64_t>(rawIDs[supplied]) == expression->id;
      // A default helper executes only when its actual was omitted. All other
      // phase expressions are mandatory, and every supplied default remains
      // in its schema result-ordinal position.
      if (isDefault && !present)
        continue;
      if (!present) {
        operation->emitError()
            << "does not contain the complete schema-ordered " << label
            << " FunctionalExpression batch; expected ID " << expression->id
            << " at result ordinal " << expression->resultOrdinal;
        return mlir::failure();
      }
      if ((expression->resultKind ==
               coverage::FunctionalExpressionResultKind::Aggregate &&
           !mlir::isa<sim::ReferencePathType>(values[supplied].getType())) ||
          !valueMatches(values[supplied].getType(), expression->resultKind,
                        expression->bitWidth, expression->flags) ||
          ((expression->resultKind ==
                coverage::FunctionalExpressionResultKind::Container ||
            expression->resultKind ==
                coverage::FunctionalExpressionResultKind::Aggregate ||
            expression->resultKind ==
                coverage::FunctionalExpressionResultKind::ClassHandle ||
            expression->resultKind ==
                coverage::FunctionalExpressionResultKind::Covergroup ||
            expression->resultKind ==
                coverage::FunctionalExpressionResultKind::Mailbox) &&
           !storageTypeMatches(values[supplied].getType(),
                               formals.lookup(expression->owner)->valueType,
                               operation))) {
        operation->emitError()
            << "has a type-mismatched " << label << " FunctionalExpression ID "
            << expression->id << " at result ordinal "
            << expression->resultOrdinal;
        return mlir::failure();
      }
      ++supplied;
    }
    if (supplied != rawIDs.size()) {
      operation->emitError()
          << "has an extra, reordered, wrong-owner, or wrong-phase " << label
          << " FunctionalExpression ID " << rawIDs[supplied];
      return mlir::failure();
    }
    return mlir::success();
  };

  bool invalid = false;
  llvm::DenseMap<uint64_t, uint64_t> expectedInterfaceScopes;
  if (!interfaceTypes.empty())
    sim::forEachDesignOp(module, [&](sim::SimScopeDeclOp scope) {
      if (auto name = scope.getInterfaceTypeAttr()) {
        uint64_t identity = interfaceTypeID(name);
        if (interfaceTypes.contains(identity))
          expectedInterfaceScopes.try_emplace(scope.getId(), identity);
      }
    });
  for (const auto &scope : schema.functionalVirtualInterfaceScopes) {
    auto found = expectedInterfaceScopes.find(scope.id);
    if (found == expectedInterfaceScopes.end() ||
        found->second != scope.interfaceType) {
      module.emitError("functional virtual interface bindings disagree with "
                       "elaborated interface scopes");
      invalid = true;
      break;
    }
  }
  if (expectedInterfaceScopes.size() !=
      schema.functionalVirtualInterfaceScopes.size()) {
    module.emitError("functional virtual interface bindings are incomplete");
    invalid = true;
  }
  module.walk([&](mlir::Operation *operation) {
    if (auto declaration =
            mlir::dyn_cast<sim::SimCovergroupDeclOp>(operation)) {
      if (!types.contains(declaration.getSchemaType())) {
        declaration.emitError(
            "covergroup schema type is absent from the embedded schema");
        invalid = true;
        return;
      }
      uint64_t baseType = 0;
      if (auto base = declaration.getBaseAttr()) {
        auto target =
            nominalSymbols.lookupNearestSymbolFrom<sim::SimCovergroupDeclOp>(
                declaration, base);
        if (!target) {
          declaration.emitError("covergroup base declaration is unresolved");
          invalid = true;
          return;
        }
        baseType = target.getSchemaType();
      }
      if (typeBases.lookup(declaration.getSchemaType()) != baseType) {
        declaration.emitError(
            "covergroup base disagrees with the embedded schema");
        invalid = true;
      }
    } else if (auto prepare =
                   mlir::dyn_cast<sim::SimCovergroupPrepareOp>(operation)) {
      auto declaration =
          nominalSymbols.lookupNearestSymbolFrom<sim::SimCovergroupDeclOp>(
              prepare, prepare.getDeclarationAttr());
      uint64_t type = declaration ? declaration.getSchemaType() : 0;
      if (!types.contains(type) ||
          mlir::failed(verifyExpressionBatch(
              prepare, prepare.getExpressionIds(), prepare.getPayloads(), type,
              Phase::Constructor, "primitive constructor", true)))
        invalid = true;
    } else if (mlir::isa<sim::SimCovergroupCandidatesOp,
                         sim::SimCovergroupBindWithOp>(operation)) {
      auto candidates =
          mlir::dyn_cast<sim::SimCovergroupCandidatesOp>(operation);
      auto bind = mlir::dyn_cast<sim::SimCovergroupBindWithOp>(operation);
      uint64_t id = candidates ? candidates.getSelector() : bind.getSelector();
      mlir::Value token = candidates ? candidates.getToken() : bind.getToken();
      auto selector = selectors.find(id);
      if (selector == selectors.end() ||
          (bind && !selector->second->withExpression)) {
        operation->emitError(
            selector == selectors.end()
                ? "has a nonexistent cross selector ID"
                : "requires a selector with a with-expression");
        invalid = true;
      } else if (auto prepare =
                     token.getDefiningOp<sim::SimCovergroupPrepareOp>()) {
        auto declaration =
            nominalSymbols.lookupNearestSymbolFrom<sim::SimCovergroupDeclOp>(
                prepare, prepare.getDeclarationAttr());
        if (!declaration || items.lookup(selector->second->cross)->type !=
                                declaration.getSchemaType()) {
          operation->emitError("has a wrong-owner cross selector ID");
          invalid = true;
        }
      }
    } else if (auto create =
                   mlir::dyn_cast<sim::SimCovergroupCreateOp>(operation)) {
      uint64_t type = declarationType(create, create.getResult().getType());
      mlir::ValueRange arguments = create.getPayloads().take_front(
          static_cast<size_t>(create.getArgumentCount()));
      mlir::ValueRange values = create.getPayloads().drop_front(
          static_cast<size_t>(create.getArgumentCount()));
      if (!types.contains(type)) {
        create.emitError("declaration schema type is absent from the embedded "
                         "functional schema");
        invalid = true;
      }
      auto expectedIt = constructorFormalsByType.find(type);
      llvm::ArrayRef<const coverage::FunctionalFormal *> expectedFormals =
          expectedIt == constructorFormalsByType.end()
              ? llvm::ArrayRef<const coverage::FunctionalFormal *>{}
              : llvm::ArrayRef<const coverage::FunctionalFormal *>(
                    expectedIt->second);
      if (create.getFormalIds().size() != expectedFormals.size()) {
        create.emitError()
            << "requires the complete schema-ordered constructor "
               "FunctionalFormal batch; expected "
            << expectedFormals.size() << " entries but got "
            << create.getFormalIds().size();
        invalid = true;
      } else {
        for (auto [index, rawID] : llvm::enumerate(create.getFormalIds())) {
          const coverage::FunctionalFormal *formal = expectedFormals[index];
          // A ref formal's payload must be a reference to the formal's type.
          mlir::Type argumentType =
              formal->direction == coverage::FunctionalFormalDirection::Ref
                  ? referenceElement(arguments[index].getType())
                  : arguments[index].getType();
          if (!argumentType ||
              (formal->resultKind ==
                   coverage::FunctionalExpressionResultKind::Aggregate &&
               formal->direction ==
                   coverage::FunctionalFormalDirection::Input &&
               !mlir::isa<sim::ReferencePathType>(argumentType)) ||
              rawID <= 0 || static_cast<uint64_t>(rawID) != formal->id ||
              !valueMatches(argumentType, formal->resultKind,
                            formal->bitWidth) ||
              !storageTypeMatches(argumentType, formal->valueType, create)) {
            create.emitError()
                << "constructor FunctionalFormal batch is reordered, "
                   "wrong-owner, or type-mismatched at schema ordinal "
                << index << "; expected ID " << formal->id;
            invalid = true;
          }
        }
      }
      if (mlir::failed(verifyExpressionBatch(create, create.getExpressionIds(),
                                             values, type, Phase::Constructor,
                                             "constructor")))
        invalid = true;
    } else if (auto read =
                   mlir::dyn_cast<sim::SimCovergroupFormalReadOp>(operation)) {
      uint64_t type = declarationType(read, read.getHandle().getType());
      auto found = read.getFormalId() > 0
                       ? formals.find(static_cast<uint64_t>(read.getFormalId()))
                       : formals.end();
      mlir::Type result = read.getResult().getType();
      auto reference = mlir::dyn_cast<sim::ArgumentRefType>(result);
      if (reference)
        result = reference.getElementType();
      if (found == formals.end() || found->second->type != type ||
          found->second->kind != coverage::FunctionalFormalKind::Constructor ||
          (found->second->resultKind ==
               coverage::FunctionalExpressionResultKind::Aggregate &&
           !reference) ||
          (reference &&
           found->second->direction !=
               coverage::FunctionalFormalDirection::Ref &&
           found->second->resultKind !=
               coverage::FunctionalExpressionResultKind::Aggregate) ||
          !valueMatches(result, found->second->resultKind,
                        found->second->bitWidth) ||
          !storageTypeMatches(result, found->second->valueType, read)) {
        read.emitError("has a nonexistent, wrong-owner, or type-mismatched "
                       "constructor FunctionalFormal ID");
        invalid = true;
      }
    } else if (auto control =
                   mlir::dyn_cast<sim::SimCovergroupStartOp>(operation)) {
      uint64_t type = declarationType(control, control.getHandle().getType());
      if (mlir::failed(verifyQueryItem(control, type, control.getItem())))
        invalid = true;
    } else if (auto control =
                   mlir::dyn_cast<sim::SimCovergroupStopOp>(operation)) {
      uint64_t type = declarationType(control, control.getHandle().getType());
      if (mlir::failed(verifyQueryItem(control, type, control.getItem())))
        invalid = true;
    } else if (auto set = mlir::dyn_cast<sim::SimCovergroupSetIntegerOptionOp>(
                   operation)) {
      uint64_t type = declarationType(set, set.getHandle().getType());
      if (mlir::failed(verifyQueryItem(set, type, set.getItem())))
        invalid = true;
    } else if (auto get = mlir::dyn_cast<sim::SimCovergroupGetIntegerOptionOp>(
                   operation)) {
      uint64_t type = declarationType(get, get.getHandle().getType());
      if (mlir::failed(verifyQueryItem(get, type, get.getItem())))
        invalid = true;
    } else if (auto set = mlir::dyn_cast<sim::SimCovergroupSetStringOptionOp>(
                   operation)) {
      uint64_t type = declarationType(set, set.getHandle().getType());
      if (mlir::failed(verifyQueryItem(set, type, set.getItem())))
        invalid = true;
    } else if (auto path = mlir::dyn_cast<sim::SimCovergroupOptionReferenceOp>(
                   operation)) {
      uint64_t type = declarationType(path, path.getHandle().getType());
      if (mlir::failed(verifyQueryItem(path, type, path.getItem())))
        invalid = true;
      else if (path.getOption() ==
                   sim::CovergroupInstanceOptionKind::CrossNumPrintMissing &&
               path.getItem() &&
               items.find(path.getItem())->second->kind !=
                   coverage::FunctionalItemKind::Cross) {
        path.emitError("requires a covergroup or cross option owner");
        invalid = true;
      }
    } else if (auto path =
                   mlir::dyn_cast<sim::SimCovergroupTypeOptionReferenceOp>(
                       operation)) {
      if (mlir::failed(verifyQueryItem(path, path.getTypeId(), path.getItem())))
        invalid = true;
    } else if (auto set =
                   mlir::dyn_cast<sim::SimCovergroupSetTypeIntegerOptionOp>(
                       operation)) {
      if (mlir::failed(verifyQueryItem(set, set.getTypeId(), set.getItem())))
        invalid = true;
    } else if (auto set =
                   mlir::dyn_cast<sim::SimCovergroupSetTypeStringOptionOp>(
                       operation)) {
      if (mlir::failed(verifyQueryItem(set, set.getTypeId(), set.getItem())))
        invalid = true;
    } else if (auto query = mlir::dyn_cast<sim::SimCovergroupInstanceQueryOp>(
                   operation)) {
      uint64_t type = declarationType(query, query.getHandle().getType());
      if (mlir::failed(verifyQueryItem(query, type, query.getItem())))
        invalid = true;
    } else if (auto query =
                   mlir::dyn_cast<sim::SimCovergroupTypeQueryOp>(operation)) {
      auto declaration =
          nominalSymbols.lookupNearestSymbolFrom<sim::SimCovergroupDeclOp>(
              query, query.getDeclarationAttr());
      uint64_t type = declaration ? declaration.getSchemaType() : uint64_t{0};
      if (mlir::failed(verifyQueryItem(query, type, query.getItem())))
        invalid = true;
    } else if (auto sample =
                   mlir::dyn_cast<sim::SimCovergroupSampleOp>(operation)) {
      uint64_t type = declarationType(sample, sample.getHandle().getType());
      if (mlir::failed(verifyExpressionBatch(sample, sample.getExpressionIds(),
                                             sample.getValues(), type,
                                             Phase::Sample, "sample")))
        invalid = true;
    }
  });
  return mlir::failure(invalid);
}

} // namespace talos

#endif
