//===- PrepareCoverageAssertion.cpp - Assertion coverage ------------------===//
//
// CoveragePreparation's assertion coverage points: the elaborated assert,
// assume, cover and expect statements.
//
//===----------------------------------------------------------------------===//

#include "CoveragePreparation.h"

#include "talos/Analysis/SimulationAnalysis.h"
#include "talos/Coverage/CoverageDatabase.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Talos/TalosOps.h"
#include "talos/Runtime/StableHash.h"

#include "mlir/IR/BuiltinAttributes.h"
#include "mlir/IR/BuiltinOps.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallBitVector.h"

#include <optional>
#include <string>
#include <utility>
#include <vector>

using namespace mlir;

namespace talos {

void CoveragePreparation::prepareAssertionCoverage() {
  struct AssertionCandidate {
    Operation *operation;
    sim::SimFuncOp function;
    SourceInfo source;
    uint64_t scope;
    uint64_t codeUnit;
    uint64_t node;
    std::string hierarchy;
    coverage::AssertionPoint point;
    bool excluded = false;
  };
  SmallVector<AssertionCandidate, 0> assertions;
  for (sim::SimDesignOp design : module.getOps<sim::SimDesignOp>()) {
    ScopeInventory &scopeInventory =
        scopeInventories.find(design.getOperation())->second;
    llvm::DenseMap<uint64_t, uint64_t> codeUnitScopes;
    for (sim::SimCodeUnitDeclOp declaration :
         design.getBody().front().getOps<sim::SimCodeUnitDeclOp>()) {
      auto scope = scopeInventory.ids.find(declaration.getScopeId());
      if (scope != scopeInventory.ids.end())
        codeUnitScopes.try_emplace(declaration.getId(), scope->second);
    }
    for (sim::SimFuncOp function :
         design.getBody().front().getOps<sim::SimFuncOp>()) {
      std::optional<uint64_t> codeUnit = function.getCodeUnitId();
      auto scope =
          codeUnit ? codeUnitScopes.find(*codeUnit) : codeUnitScopes.end();
      if (scope == codeUnitScopes.end())
        continue;
      function.walk([&](Operation *operation) {
        std::optional<ir::SVAssertionKind> sourceKind;
        if (auto concurrent =
                dyn_cast<ir::SVConcurrentAssertionStatementOp>(operation))
          sourceKind = concurrent.getAssertionKind();
        else if (auto immediate =
                     dyn_cast<ir::SVImmediateAssertionStatementOp>(operation))
          sourceKind = immediate.getAssertionKind();
        // A restrict statement only constrains formal tools; it never
        // succeeds or fails in simulation.
        if (!sourceKind || *sourceKind == ir::SVAssertionKind::Restrict)
          return;
        std::optional<SourceInfo> source = getSourceInfo(operation);
        if (!source) {
          std::optional<SourceRange> site = getSiteRange(operation);
          if (!site)
            return;
          source = SourceInfo{std::move(*site), std::nullopt, {}};
        }
        coverage::AssertionKind kind = coverage::AssertionKind::Assert;
        if (*sourceKind == ir::SVAssertionKind::Assume)
          kind = coverage::AssertionKind::Assume;
        else if (*sourceKind == ir::SVAssertionKind::CoverProperty ||
                 *sourceKind == ir::SVAssertionKind::CoverSequence)
          kind = coverage::AssertionKind::Cover;
        // A statement label arrives as a synthetic named block.
        std::string name;
        if (Operation *parent = operation->getParentOp())
          if (auto path = parent->getAttrOfType<StringAttr>("block_path");
              path && isa<ir::SVBlockStatementOp>(parent))
            name = path.getValue().rsplit('.').second.str();
        uint64_t node = 0;
        if (auto attr = operation->getAttrOfType<IntegerAttr>("node_id"))
          node = attr.getValue().getZExtValue();
        AssertionCandidate candidate{
            operation,
            function,
            std::move(*source),
            scope->second,
            *codeUnit,
            node,
            scopeInventory.hierarchies.lookup(scope->second),
            {},
            false};
        candidate.point.name = std::move(name);
        candidate.point.kind = kind;
        assertions.push_back(std::move(candidate));
      });
    }
  }

  const bool hasAssertionIncludes = llvm::any_of(
      coverageConfiguration->includes,
      [](const CoverageRule &rule) { return rule.metrics.test(3); });
  llvm::DenseMap<uint64_t, Operation *> assertionOwners;
  for (AssertionCandidate &candidate : assertions) {
    const SourceRange &expanded = candidate.source.expanded;
    FailureOr<uint64_t> file = internFile(expanded.startFile);
    if (failed(file)) {
      signalPassFailure();
      return;
    }
    uint64_t hash = appendText(TALOS_STABLE_HASH_OFFSET_BASIS, "assertion");
    hash = talos_stable_hash_append_uint_le(hash, candidate.scope, 8);
    hash = talos_stable_hash_append_uint_le(hash, candidate.codeUnit, 8);
    hash = appendSourceRange(hash, expanded, prefixMaps);
    hash = talos_stable_hash_append_uint_le(hash, candidate.node, 8);
    if (!hash)
      hash = 1;
    auto [owner, inserted] =
        assertionOwners.try_emplace(hash, candidate.operation);
    if (!inserted) {
      candidate.operation->emitError(
          "coverage assertion-point ID hash collision")
          << " with " << owner->second->getLoc();
      signalPassFailure();
      return;
    }
    candidate.point.id = hash;
    candidate.point.scope = candidate.scope;
    candidate.point.file = *file;
    candidate.point.line = expanded.startLine;
    candidate.point.column = expanded.startColumn;
    candidate.point.endLine = expanded.endLine;
    candidate.point.endColumn = expanded.endColumn;

    const std::string storedPath =
        applyPrefixMaps(expanded.startFile, prefixMaps);
    const bool included =
        !hasAssertionIncludes ||
        llvm::any_of(
            coverageConfiguration->includes, [&](const CoverageRule &rule) {
              return matchesRule(rule, 3, storedPath, candidate.hierarchy);
            });
    const CoverageRule *excludingRule = nullptr;
    for (const CoverageRule &rule : coverageConfiguration->excludes)
      if (matchesRule(rule, 3, storedPath, candidate.hierarchy)) {
        excludingRule = &rule;
        break;
      }
    std::optional<StringRef> sourceReason =
        directiveReason(directiveFiles, 3, expanded);
    if (!sourceReason && candidate.source.original)
      sourceReason =
          directiveReason(directiveFiles, 3, *candidate.source.original);
    candidate.excluded = !included || excludingRule || sourceReason;
    if (candidate.excluded) {
      StringRef reason =
          sourceReason    ? *sourceReason
          : excludingRule ? StringRef(excludingRule->reason)
                          : StringRef("not selected by coverage include rules");
      schema.exclusions.push_back(
          {hash, coverage::MetricKind::Assertion, reason.str(), 0});
    }
  }

  sortCoverageRecords(assertions, [](const AssertionCandidate &entry) {
    return coverageOrderKey(entry.point.id);
  });
  // Assertion counters follow the line counters in the dense point space.
  uint64_t firstPoint = schema.linePoints.size();
  Builder builder(&getContext());
  llvm::DenseMap<Operation *, SmallVector<FlatSymbolRefAttr>> keepalives;
  for (auto [index, candidate] : llvm::enumerate(assertions)) {
    schema.assertionPoints.push_back(candidate.point);
    if (candidate.excluded)
      continue;
    cov::set<cov::AssertionPointIndex>(
        candidate.operation, builder.getI64IntegerAttr(firstPoint + index));
    auto design = candidate.function->getParentOfType<sim::SimDesignOp>();
    auto reference =
        FlatSymbolRefAttr::get(candidate.function.getSymNameAttr());
    SmallVectorImpl<FlatSymbolRefAttr> &references =
        keepalives[design.getOperation()];
    if (!llvm::is_contained(references, reference))
      references.push_back(reference);
  }
  for (auto &[operation, references] : keepalives) {
    auto design = cast<sim::SimDesignOp>(operation);
    OpBuilder keepaliveBuilder(&getContext());
    keepaliveBuilder.setInsertionPointToStart(&design.getBody().front());
    for (FlatSymbolRefAttr reference : references)
      sim::SimCoverageKeepaliveOp::create(keepaliveBuilder, design.getLoc(),
                                          reference);
  }
  cov::set<cov::AssertionPointCount>(
      module, builder.getI64IntegerAttr(assertions.size()));
}

} // namespace talos
