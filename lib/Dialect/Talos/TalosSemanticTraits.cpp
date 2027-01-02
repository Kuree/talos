//===- TalosSemanticTraits.cpp - Semantic AST trait verifiers -------------===//

#include "talos/Dialect/SemanticTraits.h"

#include "talos/Dialect/Coverage/CoverageDialect.h"

#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/SymbolTable.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallVector.h"

#include <algorithm>
#include <functional>
#include <iterator>
#include <utility>

using namespace mlir;

namespace talos::ir::OpTrait::detail {

namespace {

size_t countDirectCoverageOptions(Operation *op) {
  if (op->getNumRegions() == 0 || op->getRegion(0).empty())
    return 0;
  return llvm::count_if(op->getRegion(0).front(), [](Operation &child) {
    return child.hasTrait<CoverageOptionNode>();
  });
}

bool isCoverageSelector(Operation &op) {
  return op.hasTrait<CoverageSelectorNode>();
}

} // namespace

size_t getSemanticChildCount(Operation *op) {
  if (op->getNumRegions() == 0 || op->getRegion(0).empty())
    return 0;
  return op->getRegion(0).front().getOperations().size();
}

bool isSemanticExpression(Operation &op) {
  return op.hasTrait<SemanticExpressionNode>();
}

std::tuple<size_t, bool, bool> getDirectCoverageTiming(Operation *op) {
  size_t count = 0;
  bool isBlockEvent = false;
  bool isClockingEvent = false;
  if (op->getNumRegions() == 0 || op->getRegion(0).empty())
    return {count, isBlockEvent, isClockingEvent};
  for (Operation &child : op->getRegion(0).front()) {
    if (!child.hasTrait<SemanticTimingNode>())
      continue;
    ++count;
    isBlockEvent |= child.hasTrait<CoverageBlockEventNode>();
    isClockingEvent |= child.hasTrait<CoverageClockingEventNode>();
  }
  return {count, isBlockEvent, isClockingEvent};
}

LogicalResult verifyCoverageOptionCount(Operation *op, uint64_t expected) {
  if (countDirectCoverageOptions(op) != expected)
    return op->emitOpError(
        "option_count must match direct coverage.option children");
  return success();
}

LogicalResult verifyCoverageExpressionPrefix(Operation *op, ArrayAttr roles,
                                             ArrayRef<int64_t> expected) {
  if (roles.size() != expected.size())
    return op->emitOpError("expression_roles has the wrong length");
  if (op->getRegion(0).empty() && !expected.empty())
    return op->emitOpError("missing coverage expression children");
  auto &children = op->getRegion(0).front().getOperations();
  auto child = children.begin();
  for (auto [role, expectedRole] : llvm::zip_equal(roles, expected)) {
    auto integer = dyn_cast<IntegerAttr>(role);
    if (!integer || integer.getInt() != expectedRole)
      return op->emitOpError("expression_roles has an invalid role order");
    if (child == children.end() || !isSemanticExpression(*child))
      return op->emitOpError("coverage expression roles must describe leading "
                             "expression children");
    ++child;
  }
  return success();
}

LogicalResult verifyCoverageBinMetadata(
    Operation *op, ArrayRef<int64_t> roles, ArrayRef<int64_t> setRanges,
    ArrayRef<int64_t> rangeItems, ArrayRef<int64_t> repeatKinds,
    ArrayRef<int64_t> hasRepeatFrom, ArrayRef<int64_t> hasRepeatTo, bool hasIff,
    bool hasNumberOfBins, bool hasSetCoverage, bool hasWith) {
  int64_t valueCount = op->getAttrOfType<IntegerAttr>("value_count").getInt();
  int64_t transitionSetCount =
      op->getAttrOfType<IntegerAttr>("transition_set_count").getInt();

  if (roles.size() != getSemanticChildCount(op))
    return op->emitOpError(
        "malformed coverage-bin child inventory: child_roles size does not "
        "match the region");
  if (valueCount < 0 || transitionSetCount < 0)
    return op->emitOpError(
        "malformed coverage-bin child inventory: value_count is out of "
        "bounds");
  if (setRanges.size() != static_cast<uint64_t>(transitionSetCount))
    return op->emitOpError(
        "malformed coverage-bin child inventory: transition-set count does "
        "not match its layout");

  size_t rangeCount = 0;
  for (int64_t count : setRanges) {
    if (count <= 0 || rangeCount > rangeItems.size() ||
        static_cast<uint64_t>(count) > rangeItems.size() - rangeCount)
      return op->emitOpError(
          "malformed coverage-bin child inventory: transition range count "
          "is out of bounds");
    rangeCount += static_cast<size_t>(count);
  }
  if (rangeCount != rangeItems.size() || repeatKinds.size() != rangeCount ||
      hasRepeatFrom.size() != rangeCount || hasRepeatTo.size() != rangeCount)
    return op->emitOpError(
        "malformed coverage-bin child inventory: transition-range arrays "
        "have inconsistent sizes");

  auto &children = op->getRegion(0).front().getOperations();
  size_t childIndex = 0;
  auto consume = [&](int64_t expected, bool selector = false) {
    if (childIndex >= roles.size() || roles[childIndex] != expected)
      return false;
    Operation &child = *std::next(children.begin(), childIndex++);
    return selector ? isCoverageSelector(child) : isSemanticExpression(child);
  };
  if (hasIff && !consume(0))
    return op->emitOpError("iff expression has no matching child role");
  if (hasNumberOfBins && !consume(1))
    return op->emitOpError("bin-count expression has no matching child role");
  if (hasSetCoverage && !consume(2))
    return op->emitOpError("set expression has no matching child role");
  if (hasWith && !consume(3))
    return op->emitOpError("with expression has no matching child role");
  if (childIndex < roles.size() && roles[childIndex] == 4 && !consume(4, true))
    return op->emitOpError("cross selection has no matching selector child");
  for (int64_t index = 0; index < valueCount; ++index)
    if (!consume(5))
      return op->emitOpError("state value has no matching child role");

  size_t rangeIndex = 0;
  for (int64_t rangesInSet : setRanges) {
    for (int64_t ordinal = 0; ordinal < rangesInSet; ++ordinal, ++rangeIndex) {
      int64_t itemCount = rangeItems[rangeIndex];
      int64_t repeatKind = repeatKinds[rangeIndex];
      int64_t hasFrom = hasRepeatFrom[rangeIndex];
      int64_t hasTo = hasRepeatTo[rangeIndex];
      if (itemCount <= 0 ||
          static_cast<uint64_t>(itemCount) > roles.size() - childIndex)
        return op->emitOpError(
            "malformed coverage-bin child inventory: transition item count "
            "is out of bounds");
      if (repeatKind < 0 || repeatKind > 3 || (hasFrom != 0 && hasFrom != 1) ||
          (hasTo != 0 && hasTo != 1) || hasTo > hasFrom ||
          ((repeatKind == 0) != (hasFrom == 0)))
        return op->emitOpError(
            "malformed coverage-bin child inventory: transition repetition "
            "metadata is invalid");
      for (int64_t item = 0; item < itemCount; ++item)
        if (!consume(6))
          return op->emitOpError("transition item has no matching child role");
      if (hasFrom && !consume(7))
        return op->emitOpError(
            "transition lower bound has no matching child role");
      if (hasTo && !consume(8))
        return op->emitOpError(
            "transition upper bound has no matching child role");
    }
  }
  if (childIndex != roles.size())
    return op->emitOpError("unexpected or out-of-order child role");
  return success();
}

LogicalResult verifySelectorChild(Operation *op, size_t index, bool selector) {
  auto &children = op->getRegion(0).front().getOperations();
  if (index >= children.size())
    return op->emitOpError("missing coverage selector child");
  Operation &child = *std::next(children.begin(), index);
  if (selector ? !isCoverageSelector(child) : !isSemanticExpression(child))
    return op->emitOpError()
           << "child " << index << " must be a "
           << (selector ? "coverage selector" : "semantic expression");
  return success();
}

LogicalResult verifySemanticReferenceGraph(Operation *root) {
  ModuleOp module = root->getParentOfType<ModuleOp>();
  IntegerAttr languageVersion;
  if (module)
    languageVersion = ::talos::cov::get<::talos::cov::LanguageVersion>(module);

  using SymbolIndex = llvm::DenseMap<StringAttr, SmallVector<Operation *, 1>>;
  SymbolIndex localSymbols;
  SymbolIndex externalSymbols;
  auto indexSymbols = [](Operation *scope, SymbolIndex &index) {
    scope->walk([&](Operation *candidate) {
      if (auto symbol = dyn_cast<SymbolOpInterface>(candidate))
        if (StringAttr name = symbol.getNameAttr())
          index[name].push_back(candidate);
    });
  };
  indexSymbols(root, localSymbols);
  if (module) {
    // Generic semantic references may name module-sibling definitions, but
    // must never bind into a different semantic root. Prune every root
    // subtree while constructing this fallback index.
    module->walk<WalkOrder::PreOrder>([&](Operation *candidate) {
      if (candidate->hasTrait<SemanticReferenceRootNode>())
        return WalkResult::skip();
      if (auto symbol = dyn_cast<SymbolOpInterface>(candidate))
        if (StringAttr name = symbol.getNameAttr())
          externalSymbols[name].push_back(candidate);
      return WalkResult::advance();
    });
  }

  auto getSymbolPath = [](Operation *symbol) {
    SmallVector<StringAttr, 8> path;
    for (Operation *current = symbol; current;
         current = current->getParentOp()) {
      // Nested SymbolRefAttr components correspond to symbol-table scopes,
      // not every symbol-bearing operation in the lexical ancestry.
      if ((current == symbol ||
           current->hasTrait<::mlir::OpTrait::SymbolTable>()) &&
          isa<SymbolOpInterface>(current)) {
        auto interface = cast<SymbolOpInterface>(current);
        if (StringAttr name = interface.getNameAttr())
          path.push_back(name);
      }
    }
    std::reverse(path.begin(), path.end());
    return path;
  };

  auto resolveInIndex = [&](SymbolRefAttr reference, const SymbolIndex &index,
                            bool requireExactPath) -> Operation * {
    SmallVector<StringAttr, 8> components{reference.getRootReference()};
    for (FlatSymbolRefAttr nested : reference.getNestedReferences())
      components.push_back(nested.getAttr());
    auto candidates = index.find(components.back());
    if (candidates == index.end())
      return nullptr;
    // A qualified reference must always validate every written component.
    // The unique-leaf shortcut is valid only for a flat reference.
    if (!requireExactPath && components.size() == 1 &&
        candidates->second.size() == 1)
      return candidates->second.front();
    Operation *resolved = nullptr;
    for (Operation *candidate : candidates->second) {
      SmallVector<StringAttr, 8> path = getSymbolPath(candidate);
      if (path.size() < components.size() ||
          !llvm::equal(ArrayRef(path).take_back(components.size()), components))
        continue;
      if (resolved)
        return nullptr;
      resolved = candidate;
    }
    return resolved;
  };
  auto resolveLocalReference = [&](SymbolRefAttr reference) -> Operation * {
    return resolveInIndex(reference, localSymbols, /*requireExactPath=*/true);
  };
  auto resolveGenericReference = [&](SymbolRefAttr reference) -> Operation * {
    // Preserve ordinary lexical lookup first. Only references not found in
    // this semantic root use the module-wide fallback.
    if (Operation *local = resolveInIndex(reference, localSymbols,
                                          /*requireExactPath=*/false))
      return local;
    return resolveInIndex(reference, externalSymbols,
                          /*requireExactPath=*/false);
  };

  auto findCoverageGroup = [](Operation *op) -> Operation * {
    for (Operation *current = op; current; current = current->getParentOp())
      if (current->hasTrait<CoverageGroupNode>())
        return current;
    return nullptr;
  };
  auto findCoveragePoint = [](Operation *op) -> Operation * {
    for (Operation *current = op; current; current = current->getParentOp())
      if (current->hasTrait<CoveragePointNode>())
        return current;
    return nullptr;
  };
  auto findCoverageCross = [](Operation *op) -> Operation * {
    for (Operation *current = op; current; current = current->getParentOp())
      if (current->hasTrait<CoverageCrossNode>())
        return current;
    return nullptr;
  };
  auto findFirstReference = [](Attribute attribute) -> SymbolRefAttr {
    SymbolRefAttr result;
    std::function<void(Attribute)> visitAttribute;
    std::function<void(Type)> visitType;
    visitType = [&](Type type) {
      type.walkImmediateSubElements(
          [&](Attribute nested) { visitAttribute(nested); },
          [&](Type nested) { visitType(nested); });
    };
    visitAttribute = [&](Attribute nested) {
      if (result)
        return;
      if (auto reference = dyn_cast<SymbolRefAttr>(nested)) {
        result = reference;
        return;
      }
      nested.walkImmediateSubElements(
          [&](Attribute child) { visitAttribute(child); },
          [&](Type child) { visitType(child); });
    };
    visitAttribute(attribute);
    return result;
  };
  auto getBaseGroup = [&](Operation *group) -> Operation * {
    Attribute base = group->getAttr("base_group");
    if (!base)
      base = ::talos::cov::get<::talos::cov::BaseGroup>(group);
    if (!base)
      return nullptr;
    SymbolRefAttr reference = findFirstReference(base);
    return reference ? resolveLocalReference(reference) : nullptr;
  };
  auto isGroupInBaseChain = [&](Operation *target, Operation *group) -> bool {
    SmallVector<Operation *, 8> visited;
    for (Operation *current = group; current; current = getBaseGroup(current)) {
      if (current == target)
        return true;
      if (llvm::is_contained(visited, current))
        return false;
      visited.push_back(current);
    }
    return false;
  };
  auto resolvedCrossTargets = [&](Operation *cross) {
    SmallVector<Operation *, 4> targets;
    if (auto references = cross->getAttrOfType<ArrayAttr>("target_symbols"))
      for (Attribute attribute : references)
        if (auto reference = dyn_cast<SymbolRefAttr>(attribute))
          if (Operation *target = resolveLocalReference(reference))
            targets.push_back(target);
    return targets;
  };

  LogicalResult result = success();
  root->walk([&](Operation *user) {
    SmallVector<std::pair<StringAttr, SymbolRefAttr>, 4> references;
    std::function<void(StringAttr, Attribute)> collectAttributes;
    std::function<void(StringAttr, Type)> collectTypes;
    collectTypes = [&](StringAttr name, Type type) {
      type.walkImmediateSubElements(
          [&](Attribute nested) { collectAttributes(name, nested); },
          [&](Type nested) { collectTypes(name, nested); });
    };
    collectAttributes = [&](StringAttr name, Attribute attribute) {
      if (auto reference = dyn_cast<SymbolRefAttr>(attribute)) {
        references.emplace_back(name, reference);
        return;
      }
      attribute.walkImmediateSubElements(
          [&](Attribute nested) { collectAttributes(name, nested); },
          [&](Type nested) { collectTypes(name, nested); });
    };
    for (NamedAttribute attribute : user->getAttrs())
      collectAttributes(attribute.getName(), attribute.getValue());

    for (const auto &[attributeName, reference] : references) {
      StringRef attribute = attributeName.getValue();
      bool requireExactPath =
          ((attribute == "base_group" || attribute == "constructor_formals" ||
            attribute == "sample_formals") &&
           user->hasTrait<CoverageGroupNode>()) ||
          (attribute == "target_symbols" &&
           user->hasTrait<CoverageCrossNode>()) ||
          ((attribute == "enclosing_cross_symbol" ||
            attribute == "target_symbol") &&
           user->hasTrait<CoverageSelectorNode>()) ||
          (attribute == "owner_symbol" && user->hasTrait<CoverageOptionNode>());
      bool isPatternReference = attribute == "referenced_symbol" &&
                                (user->hasTrait<PatternVariableNode>() ||
                                 user->hasTrait<TaggedPatternNode>());
      // This root trait owns coverage relationships and the relational
      // metadata of pattern references. Other SymbolRefs (including refs
      // nested in semantic types) have their own dialect consumers and may
      // legally use elaboration-specific paths that are not symbol-table
      // paths.
      if (!requireExactPath && !isPatternReference)
        continue;
      Operation *resolvedSymbol = requireExactPath
                                      ? resolveLocalReference(reference)
                                      : resolveGenericReference(reference);
      if (!resolvedSymbol) {
        user->emitOpError()
            << "cannot resolve " << attributeName << ' ' << reference;
        result = failure();
        continue;
      }

      if (attribute == "base_group" && user->hasTrait<CoverageGroupNode>()) {
        if (!resolvedSymbol->hasTrait<CoverageGroupNode>()) {
          user->emitOpError("base_group must resolve to a covergroup type");
          result = failure();
          continue;
        }
        auto eventKind =
            user->getAttrOfType<IntegerAttr>("coverage_event_kind");
        if (!eventKind || eventKind.getInt() != 4) {
          user->emitOpError(
              "base_group is only valid for an inherited sampling form");
          result = failure();
          continue;
        }
        if (languageVersion && languageVersion.getInt() < 2023) {
          user->emitOpError(
              "covergroup inheritance requires IEEE 1800-2023 or later");
          result = failure();
          continue;
        }
        SmallVector<Operation *, 8> baseChain{user};
        Operation *base = resolvedSymbol;
        bool hasCycle = false;
        while (base) {
          if (llvm::is_contained(baseChain, base)) {
            hasCycle = true;
            break;
          }
          baseChain.push_back(base);
          base = getBaseGroup(base);
        }
        if (hasCycle) {
          user->emitOpError("base_group chain must be acyclic");
          result = failure();
          continue;
        }
        auto inheritedHasEvent =
            user->getAttrOfType<BoolAttr>("has_coverage_event");
        auto baseHasEvent =
            resolvedSymbol->getAttrOfType<BoolAttr>("has_coverage_event");
        if (!inheritedHasEvent || !baseHasEvent ||
            inheritedHasEvent.getValue() != baseHasEvent.getValue()) {
          user->emitOpError(
              "inherited sampling-event presence must match base_group");
          result = failure();
        }
        continue;
      }
      if (attribute == "constructor_formals" || attribute == "sample_formals") {
        if (!user->hasTrait<CoverageGroupNode>() ||
            !resolvedSymbol->hasTrait<FormalArgumentNode>()) {
          user->emitOpError()
              << attribute << " must resolve to formal arguments";
          result = failure();
        } else if (attribute == "constructor_formals" &&
                   resolvedSymbol->hasAttr("is_coverage_sample_formal")) {
          user->emitOpError(
              "constructor_formals cannot name coverage sample formals");
          result = failure();
        } else if (attribute == "sample_formals" &&
                   !resolvedSymbol->hasAttr("is_coverage_sample_formal")) {
          user->emitOpError(
              "sample_formals must resolve to coverage sample formals");
          result = failure();
        } else if (!resolvedSymbol->getParentOp() ||
                   !resolvedSymbol->getParentOp()
                        ->hasTrait<CoverageGroupNode>() ||
                   !isGroupInBaseChain(resolvedSymbol->getParentOp(), user)) {
          user->emitOpError()
              << attribute
              << " must be direct formals of this covergroup or its "
                 "base-group chain";
          result = failure();
        }
        continue;
      }
      if (attribute == "target_symbols" &&
          user->hasTrait<CoverageCrossNode>()) {
        if (!resolvedSymbol->hasTrait<CoveragePointNode>()) {
          user->emitOpError("cross target_symbols must resolve to coverpoints");
          result = failure();
        } else if (!isGroupInBaseChain(findCoverageGroup(resolvedSymbol),
                                       findCoverageGroup(user))) {
          user->emitOpError(
              "cross target must belong to its enclosing covergroup or "
              "base-group chain");
          result = failure();
        }
        continue;
      }
      if (attribute == "enclosing_cross_symbol" &&
          user->hasTrait<CoverageSelectorNode>()) {
        if (!resolvedSymbol->hasTrait<CoverageCrossNode>()) {
          user->emitOpError(
              "enclosing_cross_symbol must resolve to a cover cross");
          result = failure();
        } else if (findCoverageCross(user) != resolvedSymbol) {
          user->emitOpError(
              "enclosing_cross_symbol must name the selector's enclosing "
              "cross");
          result = failure();
        }
        continue;
      }
      if (attribute == "target_symbol" &&
          user->hasTrait<CoverageSelectorNode>()) {
        Operation *targetPoint = nullptr;
        if (resolvedSymbol->hasTrait<CoveragePointNode>())
          targetPoint = resolvedSymbol;
        else if (resolvedSymbol->hasTrait<CoverageBinNode>())
          targetPoint = findCoveragePoint(resolvedSymbol);
        if (!targetPoint) {
          user->emitOpError(
              "binsof target_symbol must resolve to a coverpoint or bin");
          result = failure();
        } else {
          Operation *cross = findCoverageCross(user);
          SmallVector<Operation *, 4> targets =
              cross ? resolvedCrossTargets(cross)
                    : SmallVector<Operation *, 4>{};
          if (!llvm::is_contained(targets, targetPoint)) {
            user->emitOpError(
                "binsof target must be one of the enclosing cross targets");
            result = failure();
          }
        }
        continue;
      }
      if (attribute == "owner_symbol" && user->hasTrait<CoverageOptionNode>()) {
        auto owner = user->getAttrOfType<IntegerAttr>("owner_kind");
        Operation *actualOwner = nullptr;
        int64_t actualOwnerKind = -1;
        for (Operation *current = user->getParentOp(); current;
             current = current->getParentOp()) {
          if (current->hasTrait<CoveragePointNode>()) {
            actualOwner = current;
            actualOwnerKind = 1;
            break;
          }
          if (current->hasTrait<CoverageCrossNode>()) {
            actualOwner = current;
            actualOwnerKind = 2;
            break;
          }
          if (current->hasTrait<CoverageGroupNode>()) {
            actualOwner = current;
            actualOwnerKind = 0;
            break;
          }
        }
        bool correct = owner && owner.getInt() == actualOwnerKind &&
                       actualOwner == resolvedSymbol;
        if (!correct) {
          user->emitOpError(
              "owner_symbol must name the option's actual enclosing owner");
          result = failure();
        }
        auto optionKind = user->getAttrOfType<IntegerAttr>("option_kind");
        if (languageVersion && optionKind &&
            (optionKind.getInt() == 7 || optionKind.getInt() == 14) &&
            languageVersion.getInt() < 2023) {
          user->emitOpError("coverage option requires IEEE 1800-2023 or later");
          result = failure();
        }
        continue;
      }

      // Pattern references carry stronger invariants than a generic
      // SymbolRefAttr. Check them here, where the semantic graph has already
      // been indexed, instead of making every pattern verifier walk the
      // enclosing module independently.
      if (user->hasTrait<PatternVariableNode>()) {
        if (!resolvedSymbol->hasTrait<PatternBindingNode>()) {
          user->emitOpError("referenced pattern variable does not resolve "
                            "to a pattern binding");
          result = failure();
        }
        continue;
      }
      if (!user->hasTrait<TaggedPatternNode>())
        continue;

      if (!resolvedSymbol->hasTrait<AggregateFieldNode>()) {
        user->emitOpError("referenced tagged member does not resolve to an "
                          "aggregate field");
        result = failure();
        continue;
      }
      auto ordinal = user->getAttrOfType<IntegerAttr>("field_ordinal");
      auto offset = user->getAttrOfType<IntegerAttr>("packed_offset");
      auto targetOrdinal =
          resolvedSymbol->getAttrOfType<IntegerAttr>("field_index");
      auto targetOffset =
          resolvedSymbol->getAttrOfType<IntegerAttr>("bit_offset");
      if (!ordinal || !offset || !targetOrdinal || !targetOffset ||
          ordinal.getValue() != targetOrdinal.getValue() ||
          offset.getValue() != targetOffset.getValue()) {
        user->emitOpError("tagged pattern field metadata does not match its "
                          "referenced member");
        result = failure();
      }
    }
  });
  return result;
}

LogicalResult verifyLexicalAssertionBounds(Operation *op, Attribute bounds) {
  auto values = dyn_cast<ArrayAttr>(bounds);
  bool insideBody = false;
  for (auto *parent = op->getParentOp(); parent; parent = parent->getParentOp())
    if (parent->hasTrait<LexicalAssertionBody>()) {
      insideBody = true;
      break;
    }
  if (!insideBody || !values || values.empty() || values.size() > 2)
    return op->emitOpError("symbolic bounds require a lexical assertion body");
  bool symbolic = false;
  for (auto [index, value] : llvm::enumerate(values)) {
    if (isa<SymbolRefAttr>(value)) {
      symbolic = true;
      continue;
    }
    if (isa<DictionaryAttr>(value)) {
      SmallVector<Attribute> pending{value};
      while (!pending.empty()) {
        Attribute current = pending.pop_back_val();
        if (isa<SymbolRefAttr>(current))
          continue;
        auto node = dyn_cast<DictionaryAttr>(current);
        if (!node)
          return op->emitOpError("invalid compound lexical bound operand");
        auto function = node.getAs<SymbolRefAttr>("function");
        auto system = node.getAs<StringAttr>("system_function");
        if (function || system) {
          auto args = node.getAs<ArrayAttr>("arguments");
          auto spelling = node.getAs<StringAttr>("spelling");
          auto result = node.getAs<DictionaryAttr>("result");
          if (!args || !spelling || spelling.empty() ||
              !node.getAs<LocationAttr>("location") ||
              !node.getAs<TypeAttr>("type") ||
              node.size() != (result ? 6u : 5u))
            return op->emitOpError("invalid lexical function call");
          if (system) {
            StringRef name = system.getValue();
            StringRef source = spelling.getValue();
            if (function || args.size() != 1 ||
                (name != "$clog2" && name != "$bits") ||
                !source.consume_front(name) || !source.starts_with('(') ||
                !source.ends_with(')'))
              return op->emitOpError("invalid lexical system function call");
          }
          if (result) {
            auto type = result.getAs<TypeAttr>("type");
            auto resultSpelling = result.getAs<StringAttr>("value");
            if (result.size() != 2 || !type || type != node.get("type") ||
                !resultSpelling || resultSpelling.empty())
              return op->emitOpError("invalid lexical function result");
          }
          llvm::append_range(pending, args);
        } else if (auto operands = node.getAs<ArrayAttr>("operands")) {
          auto code = node.getAs<IntegerAttr>("operator");
          if (!code || !code.getType().isInteger(32) || operands.empty() ||
              node.size() != 2)
            return op->emitOpError("invalid lexical bound operator");
          llvm::append_range(pending, operands);
        } else {
          auto spelling = node.getAs<StringAttr>("value");
          auto type = node.getAs<TypeAttr>("type");
          auto unbased = node.get("unbased");
          if (!spelling || spelling.empty() || !type ||
              (unbased && !isa<StringAttr>(unbased)) ||
              node.size() != (unbased ? 3u : 2u))
            return op->emitOpError("invalid lexical bound literal");
        }
      }
      symbolic = true;
      continue;
    }
    if (auto number = dyn_cast<IntegerAttr>(value);
        number && number.getType().isInteger(64) &&
        !number.getValue().isNegative())
      continue;
    if (index == 1 && isa<UnitAttr>(value))
      continue; // Written '$'.
    return op->emitOpError("invalid lexical assertion bound");
  }
  if (!symbolic)
    return op->emitOpError("requires at least one symbolic assertion bound");
  return success();
}

LogicalResult verifySequenceRange(Operation *op, StringRef label, bool present,
                                  bool unbounded, bool hasMinimum,
                                  bool hasMaximum, bool hasRequiredMetadata) {
  if (!present) {
    if (hasRequiredMetadata || hasMinimum || hasMaximum || unbounded)
      return op->emitOpError()
             << "has " << label << " metadata even though the range is absent";
    return success();
  }
  if (!hasMinimum || !hasRequiredMetadata)
    return op->emitOpError() << "requires complete metadata for " << label;
  if (unbounded == hasMaximum)
    return op->emitOpError()
           << "requires exactly one of an upper bound or unbounded " << label;
  return success();
}

} // namespace talos::ir::OpTrait::detail
