//===- PrepareCoverageLine.cpp - Line coverage ----------------------------===//
//
// CoveragePreparation's line coverage points: the executable statements of
// code units' functions and the entries of continuous functions.
//
//===----------------------------------------------------------------------===//

#include "CoveragePreparation.h"

#include "talos/Analysis/SimulationAnalysis.h"
#include "talos/Coverage/CoverageDatabase.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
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

namespace {

struct PointCandidate {
  Operation *operation = nullptr;
  sim::SimFuncOp function;
  SourceInfo source;
  uint64_t scope = 0;
  uint64_t codeUnit = 0;
  uint64_t node = 0;
  uint32_t phase = 0;
  bool functionEntry = false;
  bool excluded = false;
  std::string hierarchy;
  coverage::LinePoint point;
};

} // namespace

void CoveragePreparation::prepareLineCoverage() {
  SmallVector<PointCandidate, 0> candidates;

  for (sim::SimDesignOp design : module.getOps<sim::SimDesignOp>()) {
    ScopeInventory &scopeInventory =
        scopeInventories.find(design.getOperation())->second;
    auto &scopeIDs = scopeInventory.ids;
    auto &scopeHierarchies = scopeInventory.hierarchies;

    llvm::DenseMap<uint64_t, uint64_t> codeUnitScopes;
    for (sim::SimCodeUnitDeclOp declaration :
         design.getBody().front().getOps<sim::SimCodeUnitDeclOp>()) {
      auto scope = scopeIDs.find(declaration.getScopeId());
      if (scope != scopeIDs.end())
        codeUnitScopes.try_emplace(declaration.getId(), scope->second);
    }

    for (sim::SimFuncOp function :
         design.getBody().front().getOps<sim::SimFuncOp>()) {
      std::optional<uint64_t> codeUnit = function.getCodeUnitId();
      if (!codeUnit)
        continue;
      auto scope = codeUnitScopes.find(*codeUnit);
      if (scope == codeUnitScopes.end())
        continue;

      function.walk([&](Operation *operation) {
        if (!isExecutableStatement(operation))
          return;
        std::optional<SourceInfo> source = getSourceInfo(operation);
        if (!source)
          return;
        uint64_t node = 0;
        if (auto attr = operation->getAttrOfType<IntegerAttr>("node_id"))
          node = attr.getValue().getZExtValue();
        candidates.push_back({operation,
                              function,
                              std::move(*source),
                              scope->second,
                              *codeUnit,
                              node,
                              0,
                              false,
                              false,
                              scopeHierarchies.lookup(scope->second),
                              {}});
      });

      if (function.getEntryKind() != sim::EntryKind::Continuous ||
          function->hasAttr("internal"))
        continue;
      std::optional<SourceInfo> entrySource;
      Operation *source = nullptr;
      function.walk([&](Operation *operation) {
        if (entrySource)
          return WalkResult::interrupt();
        entrySource = getSourceInfo(operation);
        if (entrySource) {
          source = operation;
          return WalkResult::interrupt();
        }
        return WalkResult::advance();
      });
      if (entrySource)
        candidates.push_back({source,
                              function,
                              std::move(*entrySource),
                              scope->second,
                              *codeUnit,
                              0,
                              1,
                              true,
                              false,
                              scopeHierarchies.lookup(scope->second),
                              {}});
    }
  }

  llvm::DenseMap<uint64_t, Operation *> pointOwners;
  for (PointCandidate &candidate : candidates) {
    auto internRange = [&](const SourceRange &range) -> LogicalResult {
      return success(succeeded(internFile(range.startFile)) &&
                     succeeded(internFile(range.endFile)));
    };
    const SourceRange &expanded = candidate.source.expanded;
    FailureOr<uint64_t> startFile = internFile(expanded.startFile);
    FailureOr<uint64_t> endFile = internFile(expanded.endFile);
    if (failed(startFile) || failed(endFile)) {
      signalPassFailure();
      return;
    }
    if ((candidate.source.original &&
         failed(internRange(*candidate.source.original))) ||
        llvm::any_of(candidate.source.macroFrames,
                     [&](const MacroFrame &frame) {
                       return (frame.definition &&
                               failed(internRange(*frame.definition))) ||
                              (frame.invocation &&
                               failed(internRange(*frame.invocation)));
                     })) {
      signalPassFailure();
      return;
    }
    uint64_t hash = appendText(TALOS_STABLE_HASH_OFFSET_BASIS, "line");
    hash = talos_stable_hash_append_uint_le(hash, candidate.scope, 8);
    hash = talos_stable_hash_append_uint_le(hash, candidate.codeUnit, 8);
    hash = appendSourceRange(hash, expanded, prefixMaps);
    hash =
        appendOptionalSourceRange(hash, candidate.source.original, prefixMaps);
    hash = talos_stable_hash_append_uint_le(
        hash, candidate.source.macroFrames.size(), 8);
    for (const MacroFrame &frame : candidate.source.macroFrames) {
      hash = talos_stable_hash_append_uint_le(hash, frame.node, 8);
      hash = appendText(hash, frame.name);
      hash = appendOptionalSourceRange(hash, frame.definition, prefixMaps);
      hash = appendOptionalSourceRange(hash, frame.invocation, prefixMaps);
    }
    hash = talos_stable_hash_append_uint_le(hash, candidate.phase, 4);
    // Frontend node identity distinguishes separate expanded occurrences
    // with the same spelling range without depending on physical IR order.
    hash = talos_stable_hash_append_uint_le(hash, candidate.node, 8);
    if (!hash)
      hash = 1;
    auto [owner, inserted] = pointOwners.try_emplace(hash, candidate.operation);
    if (!inserted) {
      candidate.operation->emitError("coverage line-point ID hash collision")
          << " with " << owner->second->getLoc();
      signalPassFailure();
      return;
    }
    candidate.point = {hash,
                       *startFile,
                       *endFile,
                       candidate.scope,
                       expanded.macroName,
                       expanded.startLine,
                       expanded.startColumn,
                       expanded.endLine,
                       expanded.endColumn,
                       candidate.phase,
                       0};

    const std::string storedPath =
        applyPrefixMaps(expanded.startFile, prefixMaps);
    const bool hasLineIncludes = llvm::any_of(
        coverageConfiguration->includes,
        [](const CoverageRule &rule) { return rule.metrics.test(0); });
    const bool included =
        !hasLineIncludes ||
        llvm::any_of(
            coverageConfiguration->includes, [&](const CoverageRule &rule) {
              return matchesRule(rule, 0, storedPath, candidate.hierarchy);
            });
    const CoverageRule *excludingRule = nullptr;
    for (const CoverageRule &rule : coverageConfiguration->excludes) {
      if (matchesRule(rule, 0, storedPath, candidate.hierarchy)) {
        excludingRule = &rule;
        break;
      }
    }
    std::optional<StringRef> sourceReason =
        directiveReason(directiveFiles, 0, candidate.source.expanded);
    if (!sourceReason && candidate.source.original)
      sourceReason =
          directiveReason(directiveFiles, 0, *candidate.source.original);
    for (const MacroFrame &frame : candidate.source.macroFrames) {
      if (!sourceReason && frame.definition)
        sourceReason = directiveReason(directiveFiles, 0, *frame.definition);
      if (!sourceReason && frame.invocation)
        sourceReason = directiveReason(directiveFiles, 0, *frame.invocation);
    }
    if (!included || excludingRule || sourceReason) {
      candidate.excluded = true;
      StringRef reason =
          sourceReason    ? *sourceReason
          : excludingRule ? StringRef(excludingRule->reason)
                          : StringRef("not selected by coverage include rules");
      schema.exclusions.push_back(
          {hash, coverage::MetricKind::Line, reason.str(), 0});
    }
  }

  sortCoverageRecords(candidates, [](const PointCandidate &entry) {
    return coverageOrderKey(entry.point.id);
  });
  schema.linePoints.reserve(candidates.size());
  Builder builder(&getContext());
  llvm::DenseMap<Operation *, SmallVector<FlatSymbolRefAttr>> keepalives;
  for (auto [index, candidate] : llvm::enumerate(candidates)) {
    schema.linePoints.push_back(candidate.point);
    Operation *target = candidate.functionEntry
                            ? candidate.function.getOperation()
                            : candidate.operation;
    if (!candidate.excluded) {
      cov::set<cov::LinePointIndex>(target, builder.getI64IntegerAttr(index));
      sim::SimDesignOp design =
          candidate.function->getParentOfType<sim::SimDesignOp>();
      if (!design) {
        candidate.function.emitError(
            "included coverage point has no enclosing design");
        signalPassFailure();
        return;
      }
      auto reference =
          FlatSymbolRefAttr::get(candidate.function.getSymNameAttr());
      SmallVectorImpl<FlatSymbolRefAttr> &references =
          keepalives[design.getOperation()];
      if (!llvm::is_contained(references, reference))
        references.push_back(reference);
    }
  }
  for (auto &[operation, references] : keepalives) {
    auto design = cast<sim::SimDesignOp>(operation);
    OpBuilder keepaliveBuilder(&getContext());
    keepaliveBuilder.setInsertionPointToStart(&design.getBody().front());
    for (FlatSymbolRefAttr reference : references)
      sim::SimCoverageKeepaliveOp::create(keepaliveBuilder, design.getLoc(),
                                          reference);
  }
  cov::set<cov::LinePointCount>(module,
                                builder.getI64IntegerAttr(candidates.size()));
}

} // namespace talos
