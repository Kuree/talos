//===- Coverage.cpp - Code coverage and the coverage database -------------===//
//
// Code coverage (points, toggles, FSMs), $coverage_control and the coverage
// queries over it, and the coverage database: snapshots, save, load (with the
// functional database name and load calls), merge and finalization.
//
//===----------------------------------------------------------------------===//

#include "CoverageShared.h"

using namespace talos::runtime::coverage;

namespace {

bool saturatingIncrement(uint64_t &value) {
  if (value == UINT64_MAX)
    return true;
  ++value;
  return false;
}

bool atomicSaturatingIncrement(std::atomic<uint64_t> &value) {
  uint64_t current = value.load(std::memory_order_relaxed);
  while (current != UINT64_MAX &&
         !value.compare_exchange_weak(current, current + 1,
                                      std::memory_order_relaxed,
                                      std::memory_order_relaxed)) {
  }
  return current == UINT64_MAX;
}

} // namespace

talos_rt_status coverage::decodeCrossSelectorDNF(
    const talos::coverage::Database &schema,
    const talos::coverage::CrossSelectorNode &root, uint64_t alternativeLimit,
    CrossSelectorDNF &result, bool substituteSetsWithFalse) {
  using namespace talos::coverage;
  result.clear();
  if (alternativeLimit == 0)
    return TALOS_RT_OUT_OF_RESOURCES;
  std::unordered_map<uint64_t, const CrossSelectorNode *> nodes;
  for (const CrossSelectorNode &node : schema.crossSelectorNodes) {
    if (node.cross != root.cross)
      continue;
    if (!nodes.emplace(node.id, &node).second)
      return TALOS_RT_INVALID_DESIGN;
  }

  std::vector<const CrossSelectorNode *> reachable;
  std::vector<const CrossSelectorNode *> pending{&root};
  std::unordered_set<uint64_t> visited;
  while (!pending.empty()) {
    const CrossSelectorNode *node = pending.back();
    pending.pop_back();
    if (!visited.insert(node->id).second)
      continue;
    reachable.push_back(node);
    for (uint32_t ordinal = 0; ordinal != node->operandCount; ++ordinal) {
      if (ordinal >= node->operandCount ||
          uint64_t{node->firstOperand} + ordinal >=
              schema.crossSelectorOperands.size())
        return TALOS_RT_INVALID_DESIGN;
      const CrossSelectorOperand &operand =
          schema.crossSelectorOperands[node->firstOperand + ordinal];
      if (operand.node != node->id || operand.ordinal != ordinal)
        return TALOS_RT_INVALID_DESIGN;
      auto child = nodes.find(operand.operand);
      if (child == nodes.end() || child->second->ordinal >= node->ordinal)
        return TALOS_RT_INVALID_DESIGN;
      pending.push_back(child->second);
    }
  }
  std::sort(reachable.begin(), reachable.end(),
            [](const auto *left, const auto *right) {
              return left->ordinal < right->ordinal;
            });

  auto termLess = [](const CrossSelectorTerm &left,
                     const CrossSelectorTerm &right) {
    return std::tie(left.condition->id, left.negated) <
           std::tie(right.condition->id, right.negated);
  };
  auto conjunctionLess = [&](const CrossSelectorConjunction &left,
                             const CrossSelectorConjunction &right) {
    return std::lexicographical_compare(left.begin(), left.end(), right.begin(),
                                        right.end(), termLess);
  };
  auto normalize = [&](CrossSelectorDNF &dnf) {
    for (CrossSelectorConjunction &conjunction : dnf) {
      std::sort(conjunction.begin(), conjunction.end(), termLess);
      conjunction.erase(std::unique(conjunction.begin(), conjunction.end(),
                                    [](const CrossSelectorTerm &left,
                                       const CrossSelectorTerm &right) {
                                      return left.condition->id ==
                                                 right.condition->id &&
                                             left.negated == right.negated;
                                    }),
                        conjunction.end());
    }
    std::sort(dnf.begin(), dnf.end(), conjunctionLess);
    dnf.erase(std::unique(dnf.begin(), dnf.end(),
                          [](const CrossSelectorConjunction &left,
                             const CrossSelectorConjunction &right) {
                            if (left.size() != right.size())
                              return false;
                            return std::equal(
                                left.begin(), left.end(), right.begin(),
                                [](const CrossSelectorTerm &leftTerm,
                                   const CrossSelectorTerm &rightTerm) {
                                  return leftTerm.condition->id ==
                                             rightTerm.condition->id &&
                                         leftTerm.negated == rightTerm.negated;
                                });
                          }),
              dnf.end());
    // An empty conjunction is true. In a disjunction it absorbs every other
    // alternative, keeping `cross_identifier || expression` canonical and
    // preventing redundant full-product rectangle expansion.
    if (!dnf.empty() && dnf.front().empty())
      dnf.resize(1);
  };

  std::unordered_map<uint64_t, CrossSelectorDNF> decoded;
  uint64_t decodedAlternativeCount = 0;
  uint64_t decodedTermCount = 0;
  auto countTerms = [&](const CrossSelectorDNF &dnf, uint64_t &count) -> bool {
    count = 0;
    for (const CrossSelectorConjunction &conjunction : dnf) {
      if (conjunction.size() > alternativeLimit - count)
        return false;
      count += conjunction.size();
    }
    return true;
  };
  for (const CrossSelectorNode *node : reachable) {
    CrossSelectorDNF nodeDNF;
    if (node->kind == CrossSelectorKind::Binsof) {
      if (!node->target || node->operandCount || node->withExpression ||
          node->constructionExpression || node->tupleSet ||
          node->matchesExpression)
        return TALOS_RT_INVALID_DESIGN;
      nodeDNF.push_back({{node, false}});
    } else if (node->kind == CrossSelectorKind::AllTuples) {
      if (node->target || node->bin || node->valueSet || node->withExpression ||
          node->constructionExpression || node->tupleSet ||
          node->matchesExpression || node->operandCount || node->flags ||
          node->matchesPolicy != CrossMatchesPolicy::None || node->matchesCount)
        return TALOS_RT_INVALID_DESIGN;
      nodeDNF.emplace_back();
    } else if (node->kind == CrossSelectorKind::Not) {
      if (node->target || node->bin || node->valueSet || node->withExpression ||
          node->constructionExpression || node->tupleSet ||
          node->matchesExpression || node->operandCount != 1)
        return TALOS_RT_INVALID_DESIGN;
      const CrossSelectorOperand &operand =
          schema.crossSelectorOperands[node->firstOperand];
      const CrossSelectorNode *child = nodes.at(operand.operand);
      if (!child || child->kind != CrossSelectorKind::Binsof ||
          !child->target || child->operandCount || child->withExpression ||
          child->constructionExpression || child->tupleSet ||
          child->matchesExpression)
        return TALOS_RT_INVALID_DESIGN;
      nodeDNF.push_back({{child, true}});
    } else if (node->kind == CrossSelectorKind::And ||
               node->kind == CrossSelectorKind::Or) {
      if (node->target || node->bin || node->valueSet || node->withExpression ||
          node->constructionExpression || node->tupleSet ||
          node->matchesExpression || node->operandCount != 2)
        return TALOS_RT_INVALID_DESIGN;
      const CrossSelectorOperand &leftOperand =
          schema.crossSelectorOperands[node->firstOperand];
      const CrossSelectorOperand &rightOperand =
          schema.crossSelectorOperands[node->firstOperand + 1];
      auto left = decoded.find(leftOperand.operand);
      auto right = decoded.find(rightOperand.operand);
      if (left == decoded.end() || right == decoded.end())
        return TALOS_RT_INVALID_DESIGN;
      if (node->kind == CrossSelectorKind::Or) {
        uint64_t leftTermCount = 0;
        uint64_t rightTermCount = 0;
        if (left->second.size() > alternativeLimit ||
            right->second.size() > alternativeLimit - left->second.size() ||
            !countTerms(left->second, leftTermCount) ||
            !countTerms(right->second, rightTermCount) ||
            rightTermCount > alternativeLimit - leftTermCount)
          return TALOS_RT_OUT_OF_RESOURCES;
        nodeDNF = left->second;
        nodeDNF.insert(nodeDNF.end(), right->second.begin(),
                       right->second.end());
      } else {
        if (!left->second.empty() &&
            right->second.size() > alternativeLimit / left->second.size())
          return TALOS_RT_OUT_OF_RESOURCES;
        nodeDNF.reserve(left->second.size() * right->second.size());
        uint64_t nodeTermCount = 0;
        for (const CrossSelectorConjunction &leftTerms : left->second)
          for (const CrossSelectorConjunction &rightTerms : right->second) {
            if (leftTerms.size() > alternativeLimit ||
                rightTerms.size() > alternativeLimit - leftTerms.size())
              return TALOS_RT_OUT_OF_RESOURCES;
            const uint64_t conjunctionSize =
                leftTerms.size() + rightTerms.size();
            if (conjunctionSize > alternativeLimit - nodeTermCount)
              return TALOS_RT_OUT_OF_RESOURCES;
            nodeTermCount += conjunctionSize;
            CrossSelectorConjunction conjunction = leftTerms;
            conjunction.insert(conjunction.end(), rightTerms.begin(),
                               rightTerms.end());
            nodeDNF.push_back(std::move(conjunction));
          }
      }
    } else if (node->kind == CrossSelectorKind::Set &&
               substituteSetsWithFalse) {
      if (!node->constructionExpression || node->target || node->bin ||
          node->valueSet || node->withExpression || node->tupleSet ||
          node->operandCount)
        return TALOS_RT_INVALID_DESIGN;
      // An empty DNF is false. Parents naturally implement false && X and
      // false || X without expanding any CrossVal value domain.
    } else {
      return TALOS_RT_INVALID_DESIGN;
    }
    normalize(nodeDNF);
    if ((!substituteSetsWithFalse && nodeDNF.empty()) ||
        nodeDNF.size() > alternativeLimit)
      return TALOS_RT_OUT_OF_RESOURCES;
    uint64_t nodeTermCount = 0;
    if (!countTerms(nodeDNF, nodeTermCount) ||
        nodeDNF.size() > alternativeLimit - decodedAlternativeCount ||
        nodeTermCount > alternativeLimit - decodedTermCount)
      return TALOS_RT_OUT_OF_RESOURCES;
    decodedAlternativeCount += nodeDNF.size();
    decodedTermCount += nodeTermCount;
    decoded.emplace(node->id, std::move(nodeDNF));
  }
  auto rootDNF = decoded.find(root.id);
  if (rootDNF == decoded.end())
    return TALOS_RT_INVALID_DESIGN;
  result = std::move(rootDNF->second);
  return TALOS_RT_OK;
}

namespace {

void setBit(std::vector<uint8_t> &data, uint64_t index, bool value) {
  uint8_t mask = uint8_t{1} << (index % 8);
  if (value)
    data[index / 8] |= mask;
  else
    data[index / 8] &= uint8_t(~mask);
}

void recordToggleBit(CoverageState &coverage, uint64_t index, bool newValue,
                     bool newUnknown) {
  bool oldValue = bit(coverage.toggleValue.data(), index);
  bool oldUnknown = bit(coverage.toggleUnknown.data(), index);
  const bool collecting =
      coverage.toggleEnabled[index] && !coverage.toggleExcluded[index];
  if (collecting && !oldUnknown && !newUnknown && oldValue != newValue) {
    uint64_t counter = index * 4 + (oldValue ? 1 : 0);
    if (saturatingIncrement(coverage.toggleCounters[counter]))
      coverage.toggleOverflow[counter] = 1;
  } else if (collecting &&
             (oldUnknown != newUnknown ||
              (oldUnknown && newUnknown && oldValue != newValue))) {
    // Subindices 2 and 3 are diagnostic-only transitions into and out of the
    // X/Z domain. X<->Z also enters subindex 2; neither enters the denominator.
    uint64_t counter = index * 4 + (newUnknown ? 2 : 3);
    if (saturatingIncrement(coverage.toggleCounters[counter]))
      coverage.toggleOverflow[counter] = 1;
  }
  setBit(coverage.toggleValue, index, newValue);
  setBit(coverage.toggleUnknown, index, newUnknown);
}

/// IEEE 1800-2023 40.2.2: record each state of `machine` that its state
/// vector now holds. Bits of `published` within [publishedLow,
/// publishedLow + publishedWidth) come from the new planes when given; the
/// others from committed static state. A vector with unknown bits holds no
/// state.
void recordFSMMachine(const talos_rt_context *context, CoverageState &coverage,
                      const CoverageFSMMachine &machine, uint32_t published,
                      uint64_t publishedLow, uint64_t publishedWidth,
                      const uint8_t *newValue, const uint8_t *newUnknown) {
  uint64_t bound = 0;
  uint64_t value = 0;
  for (const CoverageFSMSegment &segment : machine.segments) {
    const NativeStaticState *state =
        findNativeStaticState(context, segment.staticID);
    for (uint64_t index = 0; index != segment.bitWidth; ++index) {
      uint64_t stateBit = segment.stateLow + index;
      bool bitValue = false;
      bool bitUnknown = false;
      if (newValue && segment.staticID == published &&
          stateBit >= publishedLow &&
          stateBit - publishedLow < publishedWidth) {
        bitValue = bit(newValue, stateBit - publishedLow);
        bitUnknown = newUnknown && bit(newUnknown, stateBit - publishedLow);
      } else {
        if (!state || stateBit >= state->bitWidth)
          return;
        uint64_t absolute = state->bitOffset + stateBit;
        if (absolute / 64 >= context->stateValue.size() ||
            absolute / 64 >= context->stateUnknown.size())
          return;
        uint64_t mask = uint64_t{1} << (absolute % 64);
        bitValue = (context->stateValue[absolute / 64] & mask) != 0;
        bitUnknown = (context->stateUnknown[absolute / 64] & mask) != 0;
      }
      if (bitUnknown)
        return;
      if (bitValue)
        value |= uint64_t{1} << (segment.shift + index);
    }
    bound += segment.bitWidth;
  }
  if (bound != machine.width)
    return;
  for (uint32_t index : machine.states)
    if (coverage.schema->fsmStates[index].value == value &&
        coverage.fsmEnabled[index] && !coverage.fsmExcluded[index] &&
        saturatingIncrement(coverage.fsmCounters[index]))
      coverage.fsmOverflow[index] = 1;
}

bool schemaCounts(const talos::coverage::Database &schema, uint64_t &lineCount,
                  uint64_t &toggleBitCount) {
  lineCount = schema.linePoints.size();
  toggleBitCount = 0;
  for (const talos::coverage::ToggleObject &object : schema.toggleObjects) {
    if (object.bitWidth > UINT64_MAX - toggleBitCount)
      return false;
    toggleBitCount += object.bitWidth;
  }
  return true;
}

constexpr int32_t SVCovStart = 0;
constexpr int32_t SVCovStop = 1;
constexpr int32_t SVCovReset = 2;
constexpr int32_t SVCovCheck = 3;
constexpr int32_t SVCovModule = 10;
constexpr int32_t SVCovHierarchy = 11;
constexpr int32_t SVCovAssertion = 20;
constexpr int32_t SVCovFSM = 21;
constexpr int32_t SVCovStatement = 22;
constexpr int32_t SVCovToggle = 23;
constexpr int32_t SVCovOverflow = -2;
constexpr int32_t SVCovError = -1;
constexpr int32_t SVCovNoCoverage = 0;
constexpr int32_t SVCovOK = 1;
constexpr int32_t SVCovPartial = 2;

bool isValidSVControl(int32_t control) {
  return control >= SVCovStart && control <= SVCovCheck;
}

bool isValidSVCoverageType(int32_t coverageType) {
  return coverageType >= SVCovAssertion && coverageType <= SVCovToggle;
}

bool isValidSVScopeDefinition(int32_t scopeDefinition) {
  return scopeDefinition == SVCovModule || scopeDefinition == SVCovHierarchy;
}

uint64_t availableRunCoverage(const CoverageState &coverage) {
  using namespace talos::coverage;
  uint64_t flags = 0;
  for (uint64_t index = 0; index != coverage.lineCount; ++index)
    if (!coverage.lineExcluded[index]) {
      flags |= RunContainsLine;
      break;
    }
  for (uint64_t index = 0; index != coverage.toggleBitCount; ++index)
    if (!coverage.toggleExcluded[index]) {
      flags |= RunContainsToggle;
      break;
    }
  for (uint64_t index = 0; index != coverage.assertionCount; ++index)
    if (!coverage.assertionExcluded[index]) {
      flags |= RunContainsAssertion;
      break;
    }
  if (std::find(coverage.fsmExcluded.begin(), coverage.fsmExcluded.end(), 0) !=
      coverage.fsmExcluded.end())
    flags |= RunContainsFSM;
  // A declared coverage model remains functional data even when it has no
  // bins or every bin is excluded. Its identities and options must survive a
  // save; contribution to the score is decided by the coverage calculation.
  if (coverage.schema && !coverage.schema->functionalTypes.empty())
    flags |= RunContainsFunctional;
  return flags;
}

uint64_t runFlagForMetric(talos::coverage::MetricKind metric) {
  using namespace talos::coverage;
  switch (metric) {
  case MetricKind::Line:
    return RunContainsLine;
  case MetricKind::Toggle:
    return RunContainsToggle;
  case MetricKind::Functional:
    return RunContainsFunctional;
  case MetricKind::Assertion:
    return RunContainsAssertion;
  case MetricKind::FSM:
    return RunContainsFSM;
  default:
    return 0;
  }
}

void retainPersistedRunData(talos::coverage::Database &database,
                            uint64_t persistedRunFlags) {
  using namespace talos::coverage;
  for (Run &run : database.runs)
    run.flags &= persistedRunFlags;
  database.runs.erase(
      std::remove_if(database.runs.begin(), database.runs.end(),
                     [](const Run &run) { return run.flags == 0; }),
      database.runs.end());
  std::set<UUID> retainedRuns;
  for (const Run &run : database.runs)
    retainedRuns.insert(run.uuid);
  database.counters.erase(
      std::remove_if(database.counters.begin(), database.counters.end(),
                     [&](const Counter &counter) {
                       return !(persistedRunFlags &
                                runFlagForMetric(counter.metric)) ||
                              !retainedRuns.count(counter.run);
                     }),
      database.counters.end());
  if (persistedRunFlags & RunContainsFunctional)
    return;

  // Resolved functional configurations and instances are execution data. The
  // static templates remain in the exact schema fingerprint so a line/toggle
  // snapshot can still be loaded and strictly merged by the same simulator.
  database.resolvedInstances.clear();
  database.resolvedInstanceOptions.clear();
  database.functionalConfigurations.clear();
  database.functionalConfigurationOptions.clear();
  database.resolvedFunctionalItems.clear();
  database.resolvedFunctionalBins.clear();
  database.resolvedTransitionAlternatives.clear();
  database.resolvedTransitionExpansionGroups.clear();
  database.resolvedTransitionSteps.clear();
  database.resolvedCrossPlans.clear();
  database.resolvedCrossAutomaticBinCountLimbs.clear();
  database.resolvedCrossAutomaticNodes.clear();
  database.resolvedCrossAutomaticEdges.clear();
  database.resolvedCrossSelectorBindings.clear();
  database.resolvedFunctionalValueSets.clear();
  database.resolvedFunctionalValueAtoms.clear();
  database.resolvedFunctionalValueLimbs.clear();
  database.resolvedFunctionalBinPlans.clear();
  database.resolvedFunctionalBinGroups.clear();
  database.resolvedFunctionalTupleSets.clear();
  database.resolvedFunctionalTupleSetTuples.clear();
  database.resolvedFunctionalTupleSetComponents.clear();
  database.sparseCrossTuples.clear();
  database.sparseCrossTupleComponents.clear();
  database.illegalBinDiagnostics.clear();
}

bool isScopeSelected(const CoverageState &coverage, uint64_t scope,
                     const std::vector<uint64_t> &roots,
                     bool includeDescendants) {
  for (size_t depth = 0; scope && depth <= coverage.scopeParents.size();
       ++depth) {
    if (std::binary_search(roots.begin(), roots.end(), scope))
      return true;
    if (!includeDescendants)
      return false;
    auto parent = coverage.scopeParents.find(scope);
    if (parent == coverage.scopeParents.end())
      return false;
    scope = parent->second;
  }
  return false;
}

bool loadedCounterHit(const CoverageState &coverage,
                      talos::coverage::MetricKind metric, uint64_t entity,
                      uint32_t subindex) {
  if (!coverage.schema)
    return false;
  return std::any_of(coverage.schema->counters.begin(),
                     coverage.schema->counters.end(),
                     [&](const talos::coverage::Counter &counter) {
                       return counter.metric == metric &&
                              counter.entity == entity &&
                              counter.subindex == subindex && counter.value;
                     });
}

int32_t controlSelectedCoverage(CoverageState &coverage, int32_t control,
                                int32_t coverageType, int32_t scopeDefinition,
                                const std::vector<uint64_t> &roots) {
  if (!isValidSVControl(control) || !isValidSVCoverageType(coverageType) ||
      !isValidSVScopeDefinition(scopeDefinition) || roots.empty())
    return SVCovError;

  bool includeDescendants = scopeDefinition == SVCovHierarchy;
  uint64_t available = 0;
  uint64_t unavailable = 0;
  std::unordered_set<uint64_t> resetEntities;

  if (coverageType == SVCovStatement) {
    for (uint64_t index = 0; index != coverage.lineCount; ++index) {
      const auto &point = coverage.schema->linePoints[index];
      if (!isScopeSelected(coverage, point.scope, roots, includeDescendants))
        continue;
      if (coverage.lineExcluded[index]) {
        unavailable = saturatingAdd(unavailable, 1);
        continue;
      }
      available = saturatingAdd(available, 1);
      if (control == SVCovStart)
        coverage.lineEnabled[index].store(1, std::memory_order_relaxed);
      else if (control == SVCovStop)
        coverage.lineEnabled[index].store(0, std::memory_order_relaxed);
      else if (control == SVCovReset) {
        coverage.lineCounters[index].store(0, std::memory_order_relaxed);
        coverage.lineOverflow[index].store(0, std::memory_order_relaxed);
        resetEntities.insert(point.id);
      }
    }
  } else if (coverageType == SVCovFSM) {
    // IEEE 1800-2023 40.4: only FSMs identified by pragmas have states.
    for (size_t index = 0; index != coverage.fsmCounters.size(); ++index) {
      const auto &state = coverage.schema->fsmStates[index];
      if (!isScopeSelected(coverage, state.scope, roots, includeDescendants))
        continue;
      if (coverage.fsmExcluded[index]) {
        unavailable = saturatingAdd(unavailable, 1);
        continue;
      }
      available = saturatingAdd(available, 1);
      if (control == SVCovStart)
        coverage.fsmEnabled[index] = 1;
      else if (control == SVCovStop)
        coverage.fsmEnabled[index] = 0;
      else if (control == SVCovReset) {
        coverage.fsmCounters[index] = 0;
        coverage.fsmOverflow[index] = 0;
        resetEntities.insert(state.id);
      }
    }
  } else if (coverageType == SVCovAssertion) {
    for (uint64_t index = 0; index != coverage.assertionCount; ++index) {
      const auto &point = coverage.schema->assertionPoints[index];
      if (!isScopeSelected(coverage, point.scope, roots, includeDescendants))
        continue;
      if (coverage.assertionExcluded[index]) {
        unavailable = saturatingAdd(unavailable, 1);
        continue;
      }
      available = saturatingAdd(available, 1);
      if (control == SVCovStart)
        coverage.assertionEnabled[index].store(1, std::memory_order_relaxed);
      else if (control == SVCovStop)
        coverage.assertionEnabled[index].store(0, std::memory_order_relaxed);
      else if (control == SVCovReset) {
        coverage.assertionCounters[index].store(0, std::memory_order_relaxed);
        coverage.assertionOverflow[index].store(0, std::memory_order_relaxed);
        resetEntities.insert(point.id);
      }
    }
  } else {
    uint64_t base = 0;
    for (const auto &object : coverage.schema->toggleObjects) {
      bool selected =
          isScopeSelected(coverage, object.scope, roots, includeDescendants);
      for (uint64_t bitIndex = 0; bitIndex != object.bitWidth; ++bitIndex) {
        uint64_t index = base + bitIndex;
        if (!selected)
          continue;
        if (coverage.toggleExcluded[index]) {
          unavailable = saturatingAdd(unavailable, 2);
          continue;
        }
        available = saturatingAdd(available, 2);
        if (control == SVCovStart)
          coverage.toggleEnabled[index] = 1;
        else if (control == SVCovStop)
          coverage.toggleEnabled[index] = 0;
        else if (control == SVCovReset) {
          resetEntities.insert(object.id);
          std::fill_n(coverage.toggleCounters.begin() + index * 4, 4, 0);
          std::fill_n(coverage.toggleOverflow.begin() + index * 4, 4, 0);
        }
      }
      base += object.bitWidth;
    }
  }

  if (control == SVCovReset && coverage.schema) {
    talos::coverage::MetricKind metric =
        coverageType == SVCovStatement ? talos::coverage::MetricKind::Line
        : coverageType == SVCovAssertion
            ? talos::coverage::MetricKind::Assertion
        : coverageType == SVCovFSM ? talos::coverage::MetricKind::FSM
                                   : talos::coverage::MetricKind::Toggle;
    coverage.schema->counters.erase(
        std::remove_if(coverage.schema->counters.begin(),
                       coverage.schema->counters.end(),
                       [&](const talos::coverage::Counter &counter) {
                         return counter.metric == metric &&
                                resetEntities.count(counter.entity);
                       }),
        coverage.schema->counters.end());
  }

  if (control == SVCovStop || control == SVCovReset)
    return SVCovOK;
  if (!available)
    return SVCovNoCoverage;
  return unavailable ? SVCovPartial : SVCovOK;
}

int32_t querySelectedCoverage(const CoverageState &coverage,
                              int32_t coverageType, int32_t scopeDefinition,
                              const std::vector<uint64_t> &roots,
                              bool maximum) {
  if (!isValidSVCoverageType(coverageType) ||
      !isValidSVScopeDefinition(scopeDefinition) || roots.empty())
    return SVCovError;
  bool includeDescendants = scopeDefinition == SVCovHierarchy;
  uint64_t covered = 0;
  uint64_t total = 0;
  if (coverageType == SVCovStatement) {
    for (uint64_t index = 0; index != coverage.lineCount; ++index) {
      const auto &point = coverage.schema->linePoints[index];
      if (coverage.lineExcluded[index] ||
          !isScopeSelected(coverage, point.scope, roots, includeDescendants))
        continue;
      total = saturatingAdd(total, 1);
      if (coverage.lineCounters[index].load(std::memory_order_relaxed) ||
          loadedCounterHit(coverage, talos::coverage::MetricKind::Line,
                           point.id, 0))
        covered = saturatingAdd(covered, 1);
    }
  } else if (coverageType == SVCovFSM) {
    // IEEE 1800-2023 40.2.2: the states of each FSM that were reached.
    for (size_t index = 0; index != coverage.fsmCounters.size(); ++index) {
      const auto &state = coverage.schema->fsmStates[index];
      if (coverage.fsmExcluded[index] ||
          !isScopeSelected(coverage, state.scope, roots, includeDescendants))
        continue;
      total = saturatingAdd(total, 1);
      if (coverage.fsmCounters[index] ||
          loadedCounterHit(coverage, talos::coverage::MetricKind::FSM, state.id,
                           0))
        covered = saturatingAdd(covered, 1);
    }
  } else if (coverageType == SVCovAssertion) {
    // IEEE 1800-2023 40.2.2: an assertion is covered once it has succeeded.
    for (uint64_t index = 0; index != coverage.assertionCount; ++index) {
      const auto &point = coverage.schema->assertionPoints[index];
      if (coverage.assertionExcluded[index] ||
          !isScopeSelected(coverage, point.scope, roots, includeDescendants))
        continue;
      total = saturatingAdd(total, 1);
      if (coverage.assertionCounters[index].load(std::memory_order_relaxed) ||
          loadedCounterHit(coverage, talos::coverage::MetricKind::Assertion,
                           point.id, 0))
        covered = saturatingAdd(covered, 1);
    }
  } else {
    uint64_t base = 0;
    for (const auto &object : coverage.schema->toggleObjects) {
      bool selected =
          isScopeSelected(coverage, object.scope, roots, includeDescendants);
      for (uint64_t bitIndex = 0; bitIndex != object.bitWidth; ++bitIndex) {
        uint64_t index = base + bitIndex;
        if (!selected || coverage.toggleExcluded[index])
          continue;
        total = saturatingAdd(total, 2);
        for (uint32_t direction = 0; direction != 2; ++direction)
          if (coverage.toggleCounters[index * 4 + direction] ||
              loadedCounterHit(coverage, talos::coverage::MetricKind::Toggle,
                               object.id,
                               static_cast<uint32_t>(bitIndex * 4 + direction)))
            covered = saturatingAdd(covered, 1);
      }
      base += object.bitWidth;
    }
  }

  uint64_t value = maximum ? total : covered;
  return value > static_cast<uint64_t>(INT32_MAX) ? SVCovOverflow
                                                  : static_cast<int32_t>(value);
}

struct PersistentCoverageMetric {
  talos::coverage::MetricKind metric;
  uint64_t runFlag;
};

std::optional<PersistentCoverageMetric>
persistentCoverageMetric(int32_t coverageType) {
  using namespace talos::coverage;
  if (coverageType == SVCovStatement)
    return PersistentCoverageMetric{MetricKind::Line, RunContainsLine};
  if (coverageType == SVCovToggle)
    return PersistentCoverageMetric{MetricKind::Toggle, RunContainsToggle};
  if (coverageType == SVCovAssertion)
    return PersistentCoverageMetric{MetricKind::Assertion,
                                    RunContainsAssertion};
  if (coverageType == SVCovFSM)
    return PersistentCoverageMetric{MetricKind::FSM, RunContainsFSM};
  return std::nullopt;
}

void retainPersistentMetric(talos::coverage::Database &database,
                            PersistentCoverageMetric selected) {
  using namespace talos::coverage;
  database.counters.erase(
      std::remove_if(database.counters.begin(), database.counters.end(),
                     [&](const Counter &counter) {
                       return counter.metric != selected.metric;
                     }),
      database.counters.end());
  database.runs.erase(std::remove_if(database.runs.begin(), database.runs.end(),
                                     [&](Run &run) {
                                       if (!(run.flags & selected.runFlag))
                                         return true;
                                       run.flags = selected.runFlag;
                                       return false;
                                     }),
                      database.runs.end());
  database.counters.erase(
      std::remove_if(database.counters.begin(), database.counters.end(),
                     [&](const Counter &counter) {
                       return std::none_of(database.runs.begin(),
                                           database.runs.end(),
                                           [&](const Run &run) {
                                             return run.uuid == counter.run;
                                           });
                     }),
      database.counters.end());
  // Statement and toggle persistence never smuggles functional per-run state
  // into a metric-specific Clause 40 database. The typed static functional
  // schema remains present because it participates in the strict fingerprint.
  database.resolvedInstances.clear();
  database.resolvedInstanceOptions.clear();
  database.functionalConfigurations.clear();
  database.functionalConfigurationOptions.clear();
  database.resolvedFunctionalItems.clear();
  database.resolvedFunctionalBins.clear();
  database.resolvedTransitionAlternatives.clear();
  database.resolvedTransitionExpansionGroups.clear();
  database.resolvedTransitionSteps.clear();
  database.resolvedCrossPlans.clear();
  database.resolvedCrossAutomaticBinCountLimbs.clear();
  database.resolvedCrossAutomaticNodes.clear();
  database.resolvedCrossAutomaticEdges.clear();
  database.resolvedCrossSelectorBindings.clear();
  database.resolvedFunctionalValueSets.clear();
  database.resolvedFunctionalValueAtoms.clear();
  database.resolvedFunctionalValueLimbs.clear();
  database.resolvedFunctionalBinPlans.clear();
  database.resolvedFunctionalBinGroups.clear();
  database.resolvedFunctionalTupleSets.clear();
  database.resolvedFunctionalTupleSetTuples.clear();
  database.resolvedFunctionalTupleSetComponents.clear();
  database.sparseCrossTuples.clear();
  database.sparseCrossTupleComponents.clear();
  database.illegalBinDiagnostics.clear();
}

talos::coverage::Status
mergePersistentMetricSlice(talos::coverage::Database &destination,
                           const talos::coverage::Database &source,
                           PersistentCoverageMetric selected) {
  using namespace talos::coverage;
  Database result = destination;
  Status status = validate(result);
  if (status != Status::Ok)
    return status;
  status = validate(source);
  if (status != Status::Ok)
    return status;
  if (computeSchemaFingerprint(result) != computeSchemaFingerprint(source))
    return Status::SchemaMismatch;

  IndexMap<UUID, size_t> runPositions;
  for (size_t index = 0; index != result.runs.size(); ++index)
    runPositions.emplace(result.runs[index].uuid, index);
  for (const Run &run : source.runs) {
    if (run.flags != selected.runFlag)
      return Status::InvalidDatabase;
    auto found = runPositions.find(run.uuid);
    if (found == runPositions.end()) {
      runPositions.emplace(run.uuid, result.runs.size());
      result.runs.push_back(run);
      continue;
    }
    auto *existing = &result.runs[found->second];

    // Clause 40 database operations select one metric at a time. Two slices
    // from the same simulation may therefore share a run UUID while carrying
    // disjoint metric contributions. This is deliberately narrower than the
    // native database merge operation, which always rejects duplicate UUIDs.
    if ((existing->flags & selected.runFlag) || existing->name != run.name ||
        existing->status != run.status || existing->seed != run.seed ||
        existing->tags != run.tags)
      return Status::DuplicateRun;
    existing->flags |= selected.runFlag;
    existing->simulationTime =
        std::max(existing->simulationTime, run.simulationTime);
    if (!existing->timestamp ||
        (run.timestamp && run.timestamp < existing->timestamp))
      existing->timestamp = run.timestamp;
  }
  for (const Counter &counter : source.counters) {
    if (counter.metric != selected.metric)
      return Status::InvalidDatabase;
    result.counters.push_back(counter);
  }
  sortByKey(result.counters.begin(), result.counters.end(),
            [](const auto &row) {
              return std::tie(row.run, row.metric, row.entity, row.instance,
                              row.subindex);
            });
  sortByKey(result.runs.begin(), result.runs.end(),
            [](const Run &run) { return run.uuid; });
  status = validate(result);
  if (status != Status::Ok)
    return status;
  destination = std::move(result);
  return Status::Ok;
}

struct FailedCoverageSaveCleanup {
  const std::string &path;
  bool armed = false;

  ~FailedCoverageSaveCleanup() {
    if (armed)
      std::remove(path.c_str());
  }
};

} // namespace

talos_rt_status coverage::copyManagedCoverageString(talos_rt_string_v1 value,
                                                    std::string &result) {
  char scratch[8] = {};
  const char *bytes = nullptr;
  uint64_t size = 0;
  talos_rt_status status =
      talos_rt_v1_string_view(value, scratch, &bytes, &size);
  if (status != TALOS_RT_OK)
    return status;
  if (size > SIZE_MAX)
    return TALOS_RT_OUT_OF_RESOURCES;
  result = size ? std::string(bytes, static_cast<size_t>(size)) : std::string();
  return TALOS_RT_OK;
}

namespace {

uint64_t processID() {
#if defined(__unix__) || defined(__APPLE__)
  return static_cast<uint64_t>(getpid());
#else
  // Freestanding and wasm runtimes have a single process namespace. A
  // process-local static address supplies the collision-avoidance identity
  // needed by %p without introducing a host LLVM dependency or speculative
  // platform headers.
  static const uint8_t processMarker = 0;
  return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(&processMarker));
#endif
}

std::string sanitizeTestName(const std::string &name) {
  std::string result;
  result.reserve(name.size());
  for (unsigned char character : name)
    result.push_back(std::isalnum(character) || character == '.' ||
                             character == '-' || character == '_'
                         ? static_cast<char>(character)
                         : '_');
  return result.empty() ? "test" : result;
}

std::string expandOutputPath(const CoverageState &coverage) {
  if (!coverage.outputExplicit)
    return coverage.outputPath;
  std::string result;
  const std::string process = std::to_string(processID());
  const std::string test = sanitizeTestName(coverage.testName);
  for (size_t index = 0; index != coverage.outputPath.size(); ++index) {
    if (coverage.outputPath[index] == '%' &&
        index + 1 < coverage.outputPath.size()) {
      char substitution = coverage.outputPath[index + 1];
      if (substitution == 'p' || substitution == 't') {
        result += substitution == 'p' ? process : test;
        ++index;
        continue;
      }
    }
    result.push_back(coverage.outputPath[index]);
  }
  return result;
}

} // namespace

talos::coverage::UUID coverage::makeRunUUID(talos_rt_context *context,
                                            CoverageState &coverage) {
  if (!std::all_of(coverage.runUUID.begin(), coverage.runUUID.end(),
                   [](uint8_t byte) { return byte == 0; }))
    return coverage.runUUID;
  std::array<uint64_t, 4> identity{
      static_cast<uint64_t>(
          std::chrono::high_resolution_clock::now().time_since_epoch().count()),
      processID(), static_cast<uint64_t>(reinterpret_cast<uintptr_t>(context)),
      static_cast<uint64_t>(
          std::hash<std::thread::id>{}(std::this_thread::get_id()))};
  talos::coverage::Digest digest = talos::coverage::sha256(
      reinterpret_cast<const uint8_t *>(identity.data()), sizeof(identity));
  std::copy_n(digest.begin(), coverage.runUUID.size(),
              coverage.runUUID.begin());
  if (std::all_of(coverage.runUUID.begin(), coverage.runUUID.end(),
                  [](uint8_t byte) { return byte == 0; }))
    coverage.runUUID.back() = 1;
  return coverage.runUUID;
}

namespace {

talos_rt_status makeSnapshot(talos_rt_context *context, CoverageState &coverage,
                             uint32_t runStatus, uint64_t simulationTime,
                             talos::coverage::Database &result) {
  if (!coverage.schema)
    return TALOS_RT_INVALID_LIFECYCLE;
  result = *coverage.schema;
  talos::coverage::Diagnostic canonicalDiagnostic;
  auto canonicalStatus = talos::coverage::canonicalizeFunctionalConfigurations(
      result, &canonicalDiagnostic);
  if (canonicalStatus != talos::coverage::Status::Ok)
    return mapCoverageStatus(canonicalStatus);
  retainPersistedRunData(result, coverage.persistedRunFlags);
  talos::coverage::Run run;
  run.uuid = makeRunUUID(context, coverage);
  run.name = coverage.testName.empty() ? "default" : coverage.testName;
  run.status = runStatus;
  run.simulationTime = simulationTime;
  run.timestamp = static_cast<uint64_t>(
      std::chrono::duration_cast<std::chrono::nanoseconds>(
          std::chrono::system_clock::now().time_since_epoch())
          .count());
  run.seed = context->configuredSeed;
  run.flags = availableRunCoverage(coverage) & coverage.persistedRunFlags;
  run.tags = coverage.tags;
  sortByKey(run.tags.begin(), run.tags.end(),
            [](const auto &tag) { return tag; });
  if (std::any_of(
          result.runs.begin(), result.runs.end(),
          [&](const auto &existing) { return existing.uuid == run.uuid; }))
    return TALOS_RT_INVALID_LIFECYCLE;
  result.runs.push_back(run);

  if (coverage.finalized && (run.flags & talos::coverage::RunContainsLine)) {
    for (uint64_t index = 0; index != coverage.lineCount; ++index)
      result.counters.push_back(
          {run.uuid, talos::coverage::MetricKind::Line,
           result.linePoints[index].id, 0, 0,
           coverage.lineOverflow[index].load(std::memory_order_relaxed) ? 1u
                                                                        : 0u,
           coverage.lineCounters[index].load(std::memory_order_relaxed)});
  }
  if (coverage.finalized &&
      (run.flags & talos::coverage::RunContainsAssertion)) {
    for (uint64_t index = 0; index != coverage.assertionCount; ++index)
      result.counters.push_back(
          {run.uuid, talos::coverage::MetricKind::Assertion,
           result.assertionPoints[index].id, 0, 0,
           coverage.assertionOverflow[index].load(std::memory_order_relaxed)
               ? 1u
               : 0u,
           coverage.assertionCounters[index].load(std::memory_order_relaxed)});
  }
  if (coverage.finalized && (run.flags & talos::coverage::RunContainsFSM)) {
    for (size_t index = 0; index != coverage.fsmCounters.size(); ++index)
      result.counters.push_back({run.uuid, talos::coverage::MetricKind::FSM,
                                 result.fsmStates[index].id, 0, 0,
                                 coverage.fsmOverflow[index] ? 1u : 0u,
                                 coverage.fsmCounters[index]});
  }
  if (coverage.finalized && (run.flags & talos::coverage::RunContainsToggle)) {
    uint64_t base = 0;
    for (const talos::coverage::ToggleObject &object : result.toggleObjects) {
      for (uint64_t bitIndex = 0; bitIndex != object.bitWidth; ++bitIndex)
        for (uint32_t direction = 0; direction != 4; ++direction)
          result.counters.push_back(
              {run.uuid, talos::coverage::MetricKind::Toggle, object.id, 0,
               static_cast<uint32_t>(bitIndex * 4 + direction),
               coverage.toggleOverflow[(base + bitIndex) * 4 + direction] ? 1u
                                                                          : 0u,
               coverage.toggleCounters[(base + bitIndex) * 4 + direction]});
      base += object.bitWidth;
    }
  }
  if (run.flags & talos::coverage::RunContainsFunctional) {
    if (coverage.diagnosticIndex)
      result.illegalBinDiagnostics.insert(
          result.illegalBinDiagnostics.end(),
          coverage.diagnosticIndex->rows.begin(),
          coverage.diagnosticIndex->rows.end());
    using Owner = talos::coverage::FunctionalConfigurationOptionOwnerKind;
    using Option = talos::coverage::FunctionalConfigurationOptionKind;
    using ValueKind = talos::coverage::FunctionalConfigurationValueKind;
    auto appendTypeUnsignedOption = [&](uint64_t owner, Owner ownerKind,
                                        Option option, uint64_t value) {
      result.resolvedInstanceOptions.push_back({run.uuid,
                                                0,
                                                owner,
                                                ownerKind,
                                                option,
                                                ValueKind::Unsigned,
                                                {},
                                                value,
                                                0});
    };
    for (const auto &[typeID, options] : coverage.typeOptions) {
      if (options.goal)
        appendTypeUnsignedOption(typeID, Owner::Group, Option::Goal,
                                 *options.goal);
      if (options.weight)
        appendTypeUnsignedOption(typeID, Owner::Group, Option::Weight,
                                 *options.weight);
      if (options.mergeInstances)
        appendTypeUnsignedOption(typeID, Owner::Group, Option::MergeInstances,
                                 *options.mergeInstances ? 1 : 0);
      if (options.distributeFirst)
        appendTypeUnsignedOption(typeID, Owner::Group, Option::DistributeFirst,
                                 *options.distributeFirst ? 1 : 0);
      for (const auto &[item, value] : options.itemGoals)
        appendTypeUnsignedOption(item, Owner::Item, Option::Goal, value);
      for (const auto &[item, value] : options.itemWeights)
        appendTypeUnsignedOption(item, Owner::Item, Option::Weight, value);
      for (const auto &[item, value] : options.comments)
        result.resolvedInstanceOptions.push_back(
            {run.uuid, 0, item ? item : typeID,
             item ? Owner::Item : Owner::Group, Option::Comment,
             ValueKind::String, value, 0, 0});
    }
    using ResolvedKey = std::tuple<uint64_t, talos::coverage::Digest, uint64_t>;
    IndexMap<ResolvedKey, const talos::coverage::ResolvedFunctionalItem *>
        itemsByID;
    for (const auto &item : result.resolvedFunctionalItems)
      itemsByID.emplace(ResolvedKey{item.type, item.configuration, item.id},
                        &item);
    IndexMap<ResolvedKey, uint64_t> crossTemplates;
    IndexMap<std::pair<uint64_t, talos::coverage::Digest>,
             const FunctionalCoverageTypeState *>
        typesByConfiguration;
    for (const auto &[key, type] : coverage.types) {
      typesByConfiguration.emplace(
          std::make_pair(key.typeID, key.configuration), &type);
      for (const auto &cross : type.crosses)
        crossTemplates.emplace(
            ResolvedKey{key.typeID, key.configuration, cross.id},
            cross.templateItem);
    }
    IndexMap<uint64_t, const FunctionalCoverageInstanceState *>
        instancesByHandle;
    for (const auto &[handle, instance] : coverage.instances)
      instancesByHandle.emplace(handle, &instance);
    for (const auto &[handle, state] : instancesByHandle) {
      const auto &instance = *state;
      auto type =
          typesByConfiguration.find({instance.typeID, instance.configuration});
      if (type == typesByConfiguration.end())
        continue;
      IndexMap<uint64_t, const std::string *> comments;
      for (const auto &[owner, comment] : instance.comments)
        comments.emplace(owner, &comment);
      IndexMap<uint64_t, uint64_t> printMissingByItem;
      for (const auto &[owner, value] : instance.crossNumPrintMissing)
        printMissingByItem.emplace(owner, value);
      IndexSet<uint64_t> explicitPrintMissingItems;
      for (uint64_t owner : instance.explicitCrossNumPrintMissingItems)
        explicitPrintMissingItems.insert(owner);
      result.resolvedInstances.push_back(
          {run.uuid, instance.typeID, handle, instance.name,
           instance.generatedName
               ? talos::coverage::ResolvedInstanceGeneratedName
               : 0,
           instance.configuration});
      auto appendUnsignedOption =
          [&, &handle = handle](uint64_t owner, Owner ownerKind, Option option,
                                uint64_t value) {
            result.resolvedInstanceOptions.push_back({run.uuid,
                                                      handle,
                                                      owner,
                                                      ownerKind,
                                                      option,
                                                      ValueKind::Unsigned,
                                                      {},
                                                      value,
                                                      0});
          };
      appendUnsignedOption(0, Owner::Group, Option::Goal,
                           instance.instanceGoal);
      appendUnsignedOption(0, Owner::Group, Option::Weight,
                           instance.instanceWeight);
      appendUnsignedOption(0, Owner::Group, Option::AtLeast,
                           instance.groupAtLeast);
      appendUnsignedOption(0, Owner::Group, Option::CrossNumPrintMissing,
                           instance.groupCrossNumPrintMissing);
      if (auto comment = comments.find(0); comment != comments.end())
        result.resolvedInstanceOptions.push_back(
            {run.uuid, handle, 0, Owner::Group, Option::Comment,
             ValueKind::String, *comment->second, 0, 0});
      if (instance.itemGoals.size() != type->second->items.size() ||
          instance.itemWeights.size() != type->second->items.size() ||
          instance.itemAtLeast.size() != type->second->items.size())
        return TALOS_RT_INVALID_DESIGN;
      for (size_t itemIndex = 0; itemIndex != type->second->items.size();
           ++itemIndex) {
        uint64_t resolvedID = type->second->items[itemIndex];
        auto foundItem = itemsByID.find(
            {instance.typeID, instance.configuration, resolvedID});
        if (foundItem == itemsByID.end())
          return TALOS_RT_INVALID_DESIGN;
        const auto *resolved = foundItem->second;
        appendUnsignedOption(resolved->templateItem, Owner::Item, Option::Goal,
                             instance.itemGoals[itemIndex]);
        appendUnsignedOption(resolved->templateItem, Owner::Item,
                             Option::Weight, instance.itemWeights[itemIndex]);
        appendUnsignedOption(resolved->templateItem, Owner::Item,
                             Option::AtLeast, instance.itemAtLeast[itemIndex]);
        if (explicitPrintMissingItems.count(resolved->templateItem)) {
          auto printMissing = printMissingByItem.find(resolved->templateItem);
          if (resolved->kind != talos::coverage::FunctionalItemKind::Cross ||
              printMissing == printMissingByItem.end())
            return TALOS_RT_INVALID_DESIGN;
          appendUnsignedOption(resolved->templateItem, Owner::Item,
                               Option::CrossNumPrintMissing,
                               printMissing->second);
        }
        if (auto comment = comments.find(resolved->templateItem);
            comment != comments.end())
          result.resolvedInstanceOptions.push_back(
              {run.uuid, handle, resolved->templateItem, Owner::Item,
               Option::Comment, ValueKind::String, *comment->second, 0, 0});
      }
      if (instance.bins.size() != type->second->bins.size())
        return TALOS_RT_INVALID_DESIGN;
      for (const FunctionalCoverageBinState &counter : instance.bins)
        result.counters.push_back(
            {run.uuid, talos::coverage::MetricKind::Functional, counter.id,
             handle, 0, counter.overflow ? 1u : 0u, counter.count});
      for (const auto &crossEntry : instance.crossTuples) {
        const uint64_t resolvedCross = crossEntry.first;
        const auto &tuples = crossEntry.second;
        auto cross = crossTemplates.find(
            {instance.typeID, instance.configuration, resolvedCross});
        if (cross == crossTemplates.end())
          return TALOS_RT_INVALID_DESIGN;
        for (const auto &[components, counter] : tuples) {
          if (components.size() > UINT32_MAX ||
              result.sparseCrossTupleComponents.size() > UINT32_MAX ||
              components.size() >
                  UINT32_MAX - result.sparseCrossTupleComponents.size())
            return TALOS_RT_OUT_OF_RESOURCES;
          const uint32_t first =
              static_cast<uint32_t>(result.sparseCrossTupleComponents.size());
          result.sparseCrossTupleComponents.insert(
              result.sparseCrossTupleComponents.end(), components.begin(),
              components.end());
          result.sparseCrossTuples.push_back(
              {run.uuid, handle, cross->second, first,
               static_cast<uint32_t>(components.size()), counter.count,
               counter.overflow ? talos::coverage::SparseCrossTupleOverflow
                                : 0});
        }
      }
    }
  }
  sortByKey(result.runs.begin(), result.runs.end(),
            [](const auto &row) { return row.uuid; });
  sortByKey(result.counters.begin(), result.counters.end(),
            [](const auto &row) {
              return std::tie(row.run, row.metric, row.entity, row.instance,
                              row.subindex);
            });
  sortByKey(result.resolvedInstances.begin(), result.resolvedInstances.end(),
            [](const auto &row) { return std::tie(row.run, row.id); });
  sortByKey(result.resolvedInstanceOptions.begin(),
            result.resolvedInstanceOptions.end(), [](const auto &row) {
              return std::tie(row.run, row.instance, row.ownerKind, row.owner,
                              row.option);
            });
  sortByKey(result.illegalBinDiagnostics.begin(),
            result.illegalBinDiagnostics.end(), [](const auto &row) {
              return std::tie(row.run, row.instance, row.bin,
                              row.simulationTime);
            });
  struct OrderedSparseTuple {
    talos::coverage::SparseCrossTuple tuple;
    std::vector<uint64_t> components;
  };
  std::vector<OrderedSparseTuple> sparse;
  sparse.reserve(result.sparseCrossTuples.size());
  for (const auto &tuple : result.sparseCrossTuples) {
    if (uint64_t{tuple.firstComponent} + tuple.componentCount >
        result.sparseCrossTupleComponents.size())
      return TALOS_RT_INVALID_DESIGN;
    sparse.push_back(
        {tuple,
         std::vector<uint64_t>(
             result.sparseCrossTupleComponents.begin() + tuple.firstComponent,
             result.sparseCrossTupleComponents.begin() + tuple.firstComponent +
                 tuple.componentCount)});
  }
  sortByKey(sparse.begin(), sparse.end(), [](const auto &row) {
    return std::tie(row.tuple.run, row.tuple.instance, row.tuple.cross,
                    row.components);
  });
  result.sparseCrossTuples.clear();
  result.sparseCrossTupleComponents.clear();
  for (OrderedSparseTuple &entry : sparse) {
    entry.tuple.firstComponent =
        static_cast<uint32_t>(result.sparseCrossTupleComponents.size());
    result.sparseCrossTupleComponents.insert(
        result.sparseCrossTupleComponents.end(), entry.components.begin(),
        entry.components.end());
    result.sparseCrossTuples.push_back(entry.tuple);
  }
  result.schemaFingerprint = talos::coverage::computeSchemaFingerprint(result);
  return TALOS_RT_OK;
}

} // namespace

bool talos_rt_coverage_tracks_static_state_unlocked(
    const talos_rt_context *context, uint32_t staticID) {
  if (!context || !context->coverage || !context->coverage->finalized)
    return false;
  auto found = context->coverage->toggleBindings.find(staticID);
  return (found != context->coverage->toggleBindings.end() &&
          !found->second.empty()) ||
         context->coverage->fsmWatches.count(staticID) != 0;
}

void talos_rt_coverage_record_transition_unlocked(talos_rt_context *context,
                                                  uint64_t stableID,
                                                  uint64_t bitWidth,
                                                  const uint8_t *changed,
                                                  const uint8_t *newValue,
                                                  const uint8_t *newUnknown) {
  if (!context || !changed || bitWidth == 0)
    return;
  CoverageState *coverage = coverageState(context, false);
  if (!coverage || !coverage->finalized ||
      (coverage->toggleBindings.empty() && coverage->fsmWatches.empty()))
    return;

  uint32_t staticID = 0;
  int64_t signedLow = 0;
  if (!decodeNativeStatic(stableID, staticID, signedLow) || signedLow < 0)
    return;
  uint64_t publishedLow = static_cast<uint64_t>(signedLow);
  if (publishedLow > UINT64_MAX - bitWidth)
    return;
  uint64_t publishedEnd = publishedLow + bitWidth;
  if (auto watches = coverage->fsmWatches.find(staticID);
      watches != coverage->fsmWatches.end())
    for (uint64_t key : watches->second) {
      const CoverageFSMMachine &machine = coverage->fsmMachines.at(key);
      bool touched = false;
      for (const CoverageFSMSegment &segment : machine.segments)
        for (uint64_t index = 0; !touched && segment.staticID == staticID &&
                                 index != segment.bitWidth;
             ++index) {
          uint64_t stateBit = segment.stateLow + index;
          touched = stateBit >= publishedLow && stateBit < publishedEnd &&
                    bit(changed, stateBit - publishedLow);
        }
      if (touched)
        recordFSMMachine(context, *coverage, machine, staticID, publishedLow,
                         bitWidth, newValue, newUnknown);
    }
  auto found = coverage->toggleBindings.find(staticID);
  if (found == coverage->toggleBindings.end())
    return;
  const NativeStaticState *state = findNativeStaticState(context, staticID);

  for (const CoverageToggleBinding &binding : found->second) {
    uint64_t bindingEnd = binding.stateLow + binding.bitWidth;
    uint64_t overlapLow = std::max(publishedLow, binding.stateLow);
    uint64_t overlapEnd = std::min(publishedEnd, bindingEnd);
    if (overlapLow >= overlapEnd)
      continue;
    for (uint64_t stateBit = overlapLow; stateBit != overlapEnd; ++stateBit) {
      uint64_t publishedBit = stateBit - publishedLow;
      if (!bit(changed, publishedBit))
        continue;
      bool value = false;
      bool unknown = false;
      if (newValue) {
        value = bit(newValue, publishedBit);
        unknown = newUnknown && bit(newUnknown, publishedBit);
      } else {
        if (!state || stateBit >= state->bitWidth)
          continue;
        uint64_t absolute = state->bitOffset + stateBit;
        if (absolute / 64 >= context->stateValue.size() ||
            absolute / 64 >= context->stateUnknown.size())
          continue;
        uint64_t mask = uint64_t{1} << (absolute % 64);
        value = (context->stateValue[absolute / 64] & mask) != 0;
        unknown = (context->stateUnknown[absolute / 64] & mask) != 0;
      }
      recordToggleBit(*coverage,
                      binding.coverageBase + stateBit - binding.stateLow, value,
                      unknown);
    }
  }
}

extern "C" talos_rt_status
talos_rt_v1_functional_coverage_set_db_name(talos_rt_context *context,
                                            talos_rt_string_v1 name) {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  char scratch[8] = {};
  const char *bytes = nullptr;
  uint64_t size = 0;
  talos_rt_status status =
      talos_rt_v1_string_view(name, scratch, &bytes, &size);
  if (status != TALOS_RT_OK)
    return status;
  if (size > SIZE_MAX)
    return TALOS_RT_OUT_OF_RESOURCES;
  TALOS_RT_TRY {
    std::string path(bytes, static_cast<size_t>(size));
    if (path.empty())
      return TALOS_RT_INVALID_ARGUMENT;
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    CoverageState *coverage = coverageState(context, true);
    coverage->outputPath = std::move(path);
    coverage->outputExplicit = true;
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH(const std::length_error &) {
    return TALOS_RT_OUT_OF_RESOURCES;
  }
}

extern "C" talos_rt_status
talos_rt_v1_functional_coverage_load_db(talos_rt_context *context,
                                        talos_rt_string_v1 name) {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  char scratch[8] = {};
  const char *bytes = nullptr;
  uint64_t size = 0;
  talos_rt_status status =
      talos_rt_v1_string_view(name, scratch, &bytes, &size);
  if (status != TALOS_RT_OK)
    return status;
  if (size > SIZE_MAX)
    return TALOS_RT_OUT_OF_RESOURCES;
  return talos_rt_v1_coverage_load(context, bytes, size);
}

extern "C" talos_rt_status talos_rt_v1_coverage_finalize(
    talos_rt_context *context, uint64_t lineCount, uint64_t toggleBitCount,
    const uint8_t *initialValue, const uint8_t *initialUnknown,
    uint32_t persistenceMask) {
  constexpr uint64_t maxToggleBits =
      static_cast<uint64_t>(SIZE_MAX / sizeof(uint64_t) / 4);
  if (!context || (toggleBitCount && (!initialValue || !initialUnknown)) ||
      (persistenceMask & ~TALOS_RT_COVERAGE_PERSIST_ALL) != 0 ||
      lineCount >
          static_cast<uint64_t>(SIZE_MAX / sizeof(std::atomic<uint64_t>)) ||
      toggleBitCount > (UINT64_MAX - 7) / 8 || toggleBitCount > maxToggleBits)
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    CoverageState *coverage = coverageState(context, true);
    if (coverage->finalized)
      return TALOS_RT_INVALID_LIFECYCLE;
    static_assert(TALOS_RT_COVERAGE_PERSIST_LINE ==
                  talos::coverage::RunContainsLine);
    static_assert(TALOS_RT_COVERAGE_PERSIST_TOGGLE ==
                  talos::coverage::RunContainsToggle);
    static_assert(TALOS_RT_COVERAGE_PERSIST_FUNCTIONAL ==
                  talos::coverage::RunContainsFunctional);
    static_assert(TALOS_RT_COVERAGE_PERSIST_ASSERTION ==
                  talos::coverage::RunContainsAssertion);
    static_assert(TALOS_RT_COVERAGE_PERSIST_FSM ==
                  talos::coverage::RunContainsFSM);
    coverage->persistedRunFlags = persistenceMask;
    if (coverage->schema) {
      uint64_t schemaToggleBits = 0;
      for (const talos::coverage::ToggleObject &object :
           coverage->schema->toggleObjects) {
        if (object.bitWidth > UINT64_MAX - schemaToggleBits)
          return TALOS_RT_INVALID_DESIGN;
        schemaToggleBits += object.bitWidth;
      }
      if (lineCount != coverage->schema->linePoints.size() ||
          toggleBitCount != schemaToggleBits)
        return TALOS_RT_INVALID_DESIGN;
    }
    if (lineCount) {
      coverage->lineCounters =
          std::make_unique<std::atomic<uint64_t>[]>(lineCount);
      coverage->lineOverflow =
          std::make_unique<std::atomic<uint8_t>[]>(lineCount);
      coverage->lineEnabled =
          std::make_unique<std::atomic<uint8_t>[]>(lineCount);
      for (uint64_t index = 0; index != lineCount; ++index) {
        coverage->lineCounters[index].store(0, std::memory_order_relaxed);
        coverage->lineOverflow[index].store(0, std::memory_order_relaxed);
        coverage->lineEnabled[index].store(1, std::memory_order_relaxed);
      }
    }
    coverage->lineCount = lineCount;
    coverage->lineExcluded.assign(static_cast<size_t>(lineCount), 0);
    uint64_t assertionCount =
        coverage->schema ? coverage->schema->assertionPoints.size() : 0;
    if (assertionCount) {
      coverage->assertionCounters =
          std::make_unique<std::atomic<uint64_t>[]>(assertionCount);
      coverage->assertionOverflow =
          std::make_unique<std::atomic<uint8_t>[]>(assertionCount);
      coverage->assertionEnabled =
          std::make_unique<std::atomic<uint8_t>[]>(assertionCount);
      for (uint64_t index = 0; index != assertionCount; ++index) {
        coverage->assertionCounters[index].store(0, std::memory_order_relaxed);
        coverage->assertionOverflow[index].store(0, std::memory_order_relaxed);
        coverage->assertionEnabled[index].store(1, std::memory_order_relaxed);
      }
    }
    coverage->assertionCount = assertionCount;
    coverage->assertionExcluded.assign(static_cast<size_t>(assertionCount), 0);
    size_t fsmStateCount =
        coverage->schema ? coverage->schema->fsmStates.size() : 0;
    if (fsmStateCount > UINT32_MAX)
      return TALOS_RT_INVALID_DESIGN;
    coverage->fsmCounters.assign(fsmStateCount, 0);
    coverage->fsmOverflow.assign(fsmStateCount, 0);
    coverage->fsmEnabled.assign(fsmStateCount, 1);
    coverage->fsmExcluded.assign(fsmStateCount, 0);
    coverage->fsmMachines.clear();
    coverage->fsmWatches.clear();
    for (size_t index = 0; index != fsmStateCount; ++index) {
      const talos::coverage::FSMState &state =
          coverage->schema->fsmStates[index];
      CoverageFSMMachine &machine = coverage->fsmMachines[state.machine];
      machine.states.push_back(static_cast<uint32_t>(index));
      machine.width = state.width;
    }
    coverage->toggleBitCount = toggleBitCount;
    coverage->toggleCounters.assign(static_cast<size_t>(toggleBitCount * 4), 0);
    coverage->toggleOverflow.assign(static_cast<size_t>(toggleBitCount * 4), 0);
    coverage->toggleEnabled.assign(static_cast<size_t>(toggleBitCount), 1);
    coverage->toggleBound.assign(static_cast<size_t>(toggleBitCount), 0);
    coverage->toggleExcluded.assign(static_cast<size_t>(toggleBitCount), 0);
    coverage->toggleBindings.clear();
    coverage->toggleBindingsSealed = false;
    uint64_t bytes = (toggleBitCount + 7) / 8;
    if (bytes) {
      coverage->toggleValue.assign(static_cast<size_t>(bytes), 0);
      coverage->toggleUnknown.assign(static_cast<size_t>(bytes), 0);
      std::copy(initialValue, initialValue + bytes,
                coverage->toggleValue.begin());
      std::copy(initialUnknown, initialUnknown + bytes,
                coverage->toggleUnknown.begin());
    }
    if (coverage->schema) {
      std::unordered_set<uint64_t> excludedLines;
      std::unordered_set<uint64_t> excludedToggles;
      std::unordered_set<uint64_t> excludedAssertions;
      std::unordered_set<uint64_t> excludedFSMStates;
      for (const talos::coverage::Exclusion &exclusion :
           coverage->schema->exclusions) {
        if (exclusion.metric == talos::coverage::MetricKind::Line)
          excludedLines.insert(exclusion.entity);
        else if (exclusion.metric == talos::coverage::MetricKind::Toggle)
          excludedToggles.insert(exclusion.entity);
        else if (exclusion.metric == talos::coverage::MetricKind::Assertion)
          excludedAssertions.insert(exclusion.entity);
        else if (exclusion.metric == talos::coverage::MetricKind::FSM)
          excludedFSMStates.insert(exclusion.entity);
      }
      for (size_t index = 0; index != fsmStateCount; ++index)
        coverage->fsmExcluded[index] =
            excludedFSMStates.count(coverage->schema->fsmStates[index].id) != 0;
      for (uint64_t index = 0; index != lineCount; ++index)
        coverage->lineExcluded[index] =
            excludedLines.count(coverage->schema->linePoints[index].id) != 0;
      for (uint64_t index = 0; index != assertionCount; ++index)
        coverage->assertionExcluded[index] =
            excludedAssertions.count(
                coverage->schema->assertionPoints[index].id) != 0;
      uint64_t base = 0;
      for (const talos::coverage::ToggleObject &object :
           coverage->schema->toggleObjects) {
        if (excludedToggles.count(object.id))
          std::fill(coverage->toggleExcluded.begin() + base,
                    coverage->toggleExcluded.begin() + base + object.bitWidth,
                    1);
        base += object.bitWidth;
      }
      coverage->scopeParents.clear();
      coverage->definitionScopes.clear();
      for (const talos::coverage::Scope &scope : coverage->schema->scopes) {
        coverage->scopeParents.emplace(scope.id, scope.parent);
        if (!scope.definition.empty())
          coverage->definitionScopes[scope.definition].push_back(scope.id);
      }
      for (auto &entry : coverage->definitionScopes)
        std::sort(entry.second.begin(), entry.second.end());
    }
    coverage->finalized = true;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH(const std::length_error &) {
    return TALOS_RT_OUT_OF_RESOURCES;
  }
  return TALOS_RT_OK;
}

extern "C" talos_rt_status
talos_rt_v1_coverage_point_hit(talos_rt_context *context, uint64_t point,
                               uint32_t enabled) {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  CoverageState *coverage = context->coverage.get();
  if (!coverage || !coverage->finalized)
    return TALOS_RT_INVALID_LIFECYCLE;
  if (point >= coverage->lineCount) {
    // Assertion success points follow the line points.
    uint64_t assertion = point - coverage->lineCount;
    if (assertion >= coverage->assertionCount)
      return TALOS_RT_INVALID_ARGUMENT;
    if (!enabled ||
        !coverage->assertionEnabled[assertion].load(
            std::memory_order_relaxed) ||
        coverage->assertionExcluded[assertion])
      return TALOS_RT_OK;
    if (atomicSaturatingIncrement(coverage->assertionCounters[assertion]))
      coverage->assertionOverflow[assertion].store(1,
                                                   std::memory_order_relaxed);
    return TALOS_RT_OK;
  }
  if (!enabled ||
      !coverage->lineEnabled[point].load(std::memory_order_relaxed) ||
      coverage->lineExcluded[point])
    return TALOS_RT_OK;
  if (atomicSaturatingIncrement(coverage->lineCounters[point]))
    coverage->lineOverflow[point].store(1, std::memory_order_relaxed);
  return TALOS_RT_OK;
}

extern "C" talos_rt_status talos_rt_v1_coverage_toggle_transition(
    talos_rt_context *context, uint64_t firstBit, uint64_t bitCount,
    const uint8_t *value, const uint8_t *unknown) {
  if (!context || (bitCount && (!value || !unknown)))
    return TALOS_RT_INVALID_ARGUMENT;
  std::lock_guard<TalosContextMutex> lock(context->mutex);
  CoverageState *coverage = coverageState(context, false);
  if (!coverage || !coverage->finalized)
    return TALOS_RT_INVALID_LIFECYCLE;
  if (firstBit > coverage->toggleBitCount ||
      bitCount > coverage->toggleBitCount - firstBit)
    return TALOS_RT_INVALID_ARGUMENT;
  for (uint64_t local = 0; local != bitCount; ++local) {
    uint64_t index = firstBit + local;
    bool newValue = bit(value, local);
    bool newUnknown = bit(unknown, local);
    recordToggleBit(*coverage, index, newValue, newUnknown);
  }
  return TALOS_RT_OK;
}

extern "C" talos_rt_status
talos_rt_v1_coverage_toggle_seal(talos_rt_context *context) {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  std::lock_guard<TalosContextMutex> lock(context->mutex);
  CoverageState *coverage = coverageState(context, false);
  if (!coverage || !coverage->finalized || coverage->toggleBindingsSealed)
    return TALOS_RT_INVALID_LIFECYCLE;
  for (uint64_t index = 0; index != coverage->toggleBitCount; ++index)
    if (!coverage->toggleExcluded[index] && !coverage->toggleBound[index])
      return TALOS_RT_INVALID_DESIGN;
  coverage->toggleBindingsSealed = true;
  coverage->toggleBound.clear();
  // Each FSM is in its initial state when simulation starts.
  for (const auto &[key, machine] : coverage->fsmMachines)
    recordFSMMachine(context, *coverage, machine, UINT32_MAX, 0, 0, nullptr,
                     nullptr);
  return TALOS_RT_OK;
}

extern "C" talos_rt_status
talos_rt_v1_coverage_fsm_bind(talos_rt_context *context, uint64_t machineKey,
                              uint64_t shift, uint64_t bitCount,
                              uint64_t stateHandle) {
  if (!context || bitCount == 0)
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    CoverageState *coverage = coverageState(context, false);
    if (!coverage || !coverage->finalized || coverage->toggleBindingsSealed)
      return TALOS_RT_INVALID_LIFECYCLE;
    auto machine = coverage->fsmMachines.find(machineKey);
    if (machine == coverage->fsmMachines.end() ||
        shift > machine->second.width ||
        bitCount > machine->second.width - shift)
      return TALOS_RT_INVALID_DESIGN;
    uint32_t staticID = 0;
    int64_t signedLow = 0;
    if (!decodeNativeStatic(stateHandle, staticID, signedLow) || signedLow < 0)
      return TALOS_RT_INVALID_HANDLE;
    const NativeStaticState *state = findNativeStaticState(context, staticID);
    uint64_t stateLow = static_cast<uint64_t>(signedLow);
    if (!state || stateLow > state->bitWidth ||
        bitCount > state->bitWidth - stateLow)
      return TALOS_RT_INVALID_HANDLE;
    machine->second.segments.push_back({staticID, stateLow, bitCount, shift});
    std::vector<uint64_t> &watchers = coverage->fsmWatches[staticID];
    if (std::find(watchers.begin(), watchers.end(), machineKey) ==
        watchers.end())
      watchers.push_back(machineKey);
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
}

extern "C" talos_rt_status
talos_rt_v1_coverage_toggle_bind(talos_rt_context *context, uint64_t firstBit,
                                 uint64_t bitCount, uint64_t stateHandle) {
  if (!context || bitCount == 0)
    return TALOS_RT_INVALID_ARGUMENT;
  std::lock_guard<TalosContextMutex> lock(context->mutex);
  CoverageState *coverage = coverageState(context, false);
  if (!coverage || !coverage->finalized)
    return TALOS_RT_INVALID_LIFECYCLE;
  if (coverage->toggleBindingsSealed)
    return TALOS_RT_INVALID_LIFECYCLE;
  if (firstBit > coverage->toggleBitCount ||
      bitCount > coverage->toggleBitCount - firstBit)
    return TALOS_RT_INVALID_ARGUMENT;
  uint32_t staticID = 0;
  int64_t signedLow = 0;
  if (!decodeNativeStatic(stateHandle, staticID, signedLow) || signedLow < 0)
    return TALOS_RT_INVALID_HANDLE;
  const NativeStaticState *state = findNativeStaticState(context, staticID);
  uint64_t stateLow = static_cast<uint64_t>(signedLow);
  if (!state || stateLow > state->bitWidth ||
      bitCount > state->bitWidth - stateLow)
    return TALOS_RT_INVALID_HANDLE;
  for (uint64_t index = firstBit; index != firstBit + bitCount; ++index)
    if (coverage->toggleBound[index])
      return TALOS_RT_INVALID_DESIGN;
  std::fill(coverage->toggleBound.begin() + firstBit,
            coverage->toggleBound.begin() + firstBit + bitCount, 1);
  coverage->toggleBindings[staticID].push_back({firstBit, stateLow, bitCount});
  return TALOS_RT_OK;
}

extern "C" talos_rt_status
talos_rt_v1_coverage_reset(talos_rt_context *context, uint32_t metric,
                           const uint8_t *currentValue,
                           const uint8_t *currentUnknown) {
  if (!context || (metric != TALOS_RT_COVERAGE_STATEMENT &&
                   metric != TALOS_RT_COVERAGE_TOGGLE &&
                   metric != TALOS_RT_COVERAGE_ASSERTION &&
                   metric != TALOS_RT_COVERAGE_FSM))
    return TALOS_RT_INVALID_ARGUMENT;
  std::lock_guard<TalosContextMutex> lock(context->mutex);
  CoverageState *coverage = coverageState(context, false);
  if (!coverage || !coverage->finalized)
    return TALOS_RT_INVALID_LIFECYCLE;
  if (metric == TALOS_RT_COVERAGE_STATEMENT) {
    for (uint64_t index = 0; index != coverage->lineCount; ++index) {
      coverage->lineCounters[index].store(0, std::memory_order_relaxed);
      coverage->lineOverflow[index].store(0, std::memory_order_relaxed);
    }
  } else if (metric == TALOS_RT_COVERAGE_ASSERTION) {
    for (uint64_t index = 0; index != coverage->assertionCount; ++index) {
      coverage->assertionCounters[index].store(0, std::memory_order_relaxed);
      coverage->assertionOverflow[index].store(0, std::memory_order_relaxed);
    }
  } else if (metric == TALOS_RT_COVERAGE_FSM) {
    std::fill(coverage->fsmCounters.begin(), coverage->fsmCounters.end(), 0);
    std::fill(coverage->fsmOverflow.begin(), coverage->fsmOverflow.end(), 0);
  } else {
    if (coverage->toggleBitCount && (!currentValue || !currentUnknown))
      return TALOS_RT_INVALID_ARGUMENT;
    std::fill(coverage->toggleCounters.begin(), coverage->toggleCounters.end(),
              0);
    std::fill(coverage->toggleOverflow.begin(), coverage->toggleOverflow.end(),
              0);
    uint64_t bytes = (coverage->toggleBitCount + 7) / 8;
    if (bytes) {
      std::copy(currentValue, currentValue + bytes,
                coverage->toggleValue.begin());
      std::copy(currentUnknown, currentUnknown + bytes,
                coverage->toggleUnknown.begin());
    }
  }
  if (coverage->schema)
    coverage->schema->counters.erase(
        std::remove_if(coverage->schema->counters.begin(),
                       coverage->schema->counters.end(),
                       [&](const talos::coverage::Counter &counter) {
                         return static_cast<uint32_t>(counter.metric) == metric;
                       }),
        coverage->schema->counters.end());
  return TALOS_RT_OK;
}

extern "C" talos_rt_status talos_rt_v1_coverage_query(talos_rt_context *context,
                                                      uint32_t metric,
                                                      uint64_t *outCovered,
                                                      uint64_t *outTotal,
                                                      double *outPercentage) {
  if (!context || !outCovered || !outTotal || !outPercentage ||
      (metric != TALOS_RT_COVERAGE_STATEMENT &&
       metric != TALOS_RT_COVERAGE_TOGGLE &&
       metric != TALOS_RT_COVERAGE_ASSERTION &&
       metric != TALOS_RT_COVERAGE_FSM))
    return TALOS_RT_INVALID_ARGUMENT;
  std::lock_guard<TalosContextMutex> lock(context->mutex);
  CoverageState *coverage = coverageState(context, false);
  if (!coverage || !coverage->finalized)
    return TALOS_RT_INVALID_LIFECYCLE;
  uint64_t covered = 0, total = 0;
  auto loaded = [&](talos::coverage::MetricKind loadedMetric, uint64_t entity,
                    uint32_t subindex) {
    uint64_t value = 0;
    if (!coverage->schema)
      return value;
    for (const talos::coverage::Counter &counter : coverage->schema->counters)
      if (counter.metric == loadedMetric && counter.entity == entity &&
          counter.subindex == subindex)
        value = saturatingAdd(value, counter.value);
    return value;
  };
  if (metric == TALOS_RT_COVERAGE_STATEMENT) {
    for (uint64_t index = 0; index != coverage->lineCount; ++index) {
      if (coverage->lineExcluded[index])
        continue;
      ++total;
      uint64_t entity =
          coverage->schema ? coverage->schema->linePoints[index].id : index;
      covered +=
          coverage->lineCounters[index].load(std::memory_order_relaxed) != 0 ||
          loaded(talos::coverage::MetricKind::Line, entity, 0) != 0;
    }
  } else if (metric == TALOS_RT_COVERAGE_FSM) {
    for (size_t index = 0; index != coverage->fsmCounters.size(); ++index) {
      if (coverage->fsmExcluded[index])
        continue;
      ++total;
      covered += coverage->fsmCounters[index] != 0 ||
                 loaded(talos::coverage::MetricKind::FSM,
                        coverage->schema->fsmStates[index].id, 0) != 0;
    }
  } else if (metric == TALOS_RT_COVERAGE_ASSERTION) {
    for (uint64_t index = 0; index != coverage->assertionCount; ++index) {
      if (coverage->assertionExcluded[index])
        continue;
      ++total;
      covered += coverage->assertionCounters[index].load(
                     std::memory_order_relaxed) != 0 ||
                 loaded(talos::coverage::MetricKind::Assertion,
                        coverage->schema->assertionPoints[index].id, 0) != 0;
    }
  } else {
    if (!coverage->schema) {
      for (uint64_t index = 0; index != coverage->toggleBitCount; ++index) {
        total += 2;
        covered += coverage->toggleCounters[index * 4] != 0;
        covered += coverage->toggleCounters[index * 4 + 1] != 0;
      }
      *outCovered = covered;
      *outTotal = total;
      *outPercentage = total ? 100.0 * static_cast<double>(covered) /
                                   static_cast<double>(total)
                             : 0.0;
      return TALOS_RT_OK;
    }
    uint64_t base = 0;
    for (const talos::coverage::ToggleObject &object :
         coverage->schema->toggleObjects) {
      for (uint64_t bitIndex = 0; bitIndex != object.bitWidth; ++bitIndex) {
        if (coverage->toggleExcluded[base + bitIndex])
          continue;
        total += 2;
        covered += coverage->toggleCounters[(base + bitIndex) * 4] != 0 ||
                   loaded(talos::coverage::MetricKind::Toggle, object.id,
                          static_cast<uint32_t>(bitIndex * 4)) != 0;
        covered += coverage->toggleCounters[(base + bitIndex) * 4 + 1] != 0 ||
                   loaded(talos::coverage::MetricKind::Toggle, object.id,
                          static_cast<uint32_t>(bitIndex * 4 + 1)) != 0;
      }
      base += object.bitWidth;
    }
  }
  *outCovered = covered;
  *outTotal = total;
  *outPercentage =
      total ? 100.0 * static_cast<double>(covered) / static_cast<double>(total)
            : 0.0;
  return TALOS_RT_OK;
}

extern "C" talos_rt_status talos_rt_v1_coverage_control_definition(
    talos_rt_context *context, int32_t control, int32_t coverageType,
    int32_t scopeDefinition, talos_rt_string_v1 definition,
    int32_t *outStatus) {
  if (!context || !outStatus)
    return TALOS_RT_INVALID_ARGUMENT;
  char scratch[8] = {};
  const char *bytes = nullptr;
  uint64_t size = 0;
  talos_rt_status status =
      talos_rt_v1_string_view(definition, scratch, &bytes, &size);
  if (status != TALOS_RT_OK)
    return status;
  if (size > SIZE_MAX)
    return TALOS_RT_OUT_OF_RESOURCES;
  TALOS_RT_TRY {
    std::string name =
        size ? std::string(bytes, static_cast<size_t>(size)) : std::string();
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    CoverageState *coverage = coverageState(context, false);
    if (!coverage || !coverage->finalized)
      return TALOS_RT_INVALID_LIFECYCLE;
    auto found = coverage->definitionScopes.find(name);
    if (found == coverage->definitionScopes.end()) {
      *outStatus = SVCovError;
      return TALOS_RT_OK;
    }
    *outStatus = controlSelectedCoverage(*coverage, control, coverageType,
                                         scopeDefinition, found->second);
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH(const std::length_error &) {
    return TALOS_RT_OUT_OF_RESOURCES;
  }
}

talos_rt_status talos_rt_coverage_scope_for_path(talos_rt_context *context,
                                                 std::string_view path,
                                                 uint64_t &scopeID) {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  std::lock_guard<TalosContextMutex> lock(context->mutex);
  CoverageState *coverage = coverageState(context, false);
  if (!coverage || !coverage->finalized || !coverage->schema)
    return TALOS_RT_INVALID_LIFECYCLE;
  for (const talos::coverage::Scope &scope : coverage->schema->scopes)
    if (scope.name == path) {
      scopeID = scope.id;
      return TALOS_RT_OK;
    }
  return TALOS_RT_INVALID_ARGUMENT;
}

extern "C" talos_rt_status talos_rt_v1_coverage_control_instance(
    talos_rt_context *context, int32_t control, int32_t coverageType,
    int32_t scopeDefinition, uint64_t coverageScopeID, int32_t *outStatus) {
  if (!context || !outStatus || !coverageScopeID)
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    CoverageState *coverage = coverageState(context, false);
    if (!coverage || !coverage->finalized)
      return TALOS_RT_INVALID_LIFECYCLE;
    if (!coverage->scopeParents.count(coverageScopeID)) {
      *outStatus = SVCovError;
      return TALOS_RT_OK;
    }
    std::vector<uint64_t> roots{coverageScopeID};
    *outStatus = controlSelectedCoverage(*coverage, control, coverageType,
                                         scopeDefinition, roots);
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH(const std::length_error &) {
    return TALOS_RT_OUT_OF_RESOURCES;
  }
}

extern "C" talos_rt_status talos_rt_v1_coverage_query_definition(
    talos_rt_context *context, int32_t coverageType, int32_t scopeDefinition,
    talos_rt_string_v1 definition, uint32_t maximum, int32_t *outValue) {
  if (!context || !outValue || maximum > 1)
    return TALOS_RT_INVALID_ARGUMENT;
  char scratch[8] = {};
  const char *bytes = nullptr;
  uint64_t size = 0;
  talos_rt_status status =
      talos_rt_v1_string_view(definition, scratch, &bytes, &size);
  if (status != TALOS_RT_OK)
    return status;
  if (size > SIZE_MAX)
    return TALOS_RT_OUT_OF_RESOURCES;
  TALOS_RT_TRY {
    std::string name =
        size ? std::string(bytes, static_cast<size_t>(size)) : std::string();
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    CoverageState *coverage = coverageState(context, false);
    if (!coverage || !coverage->finalized)
      return TALOS_RT_INVALID_LIFECYCLE;
    auto found = coverage->definitionScopes.find(name);
    if (found == coverage->definitionScopes.end()) {
      *outValue = SVCovError;
      return TALOS_RT_OK;
    }
    *outValue = querySelectedCoverage(*coverage, coverageType, scopeDefinition,
                                      found->second, maximum != 0);
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH(const std::length_error &) {
    return TALOS_RT_OUT_OF_RESOURCES;
  }
}

extern "C" talos_rt_status talos_rt_v1_coverage_query_instance(
    talos_rt_context *context, int32_t coverageType, int32_t scopeDefinition,
    uint64_t coverageScopeID, uint32_t maximum, int32_t *outValue) {
  if (!context || !outValue || !coverageScopeID || maximum > 1)
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    CoverageState *coverage = coverageState(context, false);
    if (!coverage || !coverage->finalized)
      return TALOS_RT_INVALID_LIFECYCLE;
    if (!coverage->scopeParents.count(coverageScopeID)) {
      *outValue = SVCovError;
      return TALOS_RT_OK;
    }
    std::vector<uint64_t> roots{coverageScopeID};
    *outValue = querySelectedCoverage(*coverage, coverageType, scopeDefinition,
                                      roots, maximum != 0);
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH(const std::length_error &) {
    return TALOS_RT_OUT_OF_RESOURCES;
  }
}

std::optional<int32_t>
talos_rt_coverage_fsm_instance_count(talos_rt_context *context,
                                     uint64_t coverageScopeID) {
  TALOS_RT_TRY {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    CoverageState *coverage = coverageState(context, false);
    if (!coverage || !coverage->finalized ||
        !(coverage->persistedRunFlags & talos::coverage::RunContainsFSM) ||
        !coverage->scopeParents.count(coverageScopeID))
      return std::nullopt;
    int32_t count = querySelectedCoverage(*coverage, SVCovFSM, SVCovModule,
                                          {coverageScopeID}, false);
    if (count >= 0)
      return count;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {}
  TALOS_RT_CATCH(const std::length_error &) {}
  return std::nullopt;
}

extern "C" talos_rt_status talos_rt_v1_coverage_database_save(
    talos_rt_context *context, int32_t coverageType, talos_rt_string_v1 name,
    int32_t *outStatus) {
  if (!context || !outStatus)
    return TALOS_RT_INVALID_ARGUMENT;
  *outStatus = SVCovError;
  std::string path;
  FailedCoverageSaveCleanup cleanup{path};
  TALOS_RT_TRY {
    talos_rt_status status = copyManagedCoverageString(name, path);
    if (status != TALOS_RT_OK)
      return status;
    if (path.empty())
      return TALOS_RT_OK;
    if (!isValidSVCoverageType(coverageType)) {
      cleanup.armed = true;
      return TALOS_RT_OK;
    }
    std::optional<PersistentCoverageMetric> selected =
        persistentCoverageMetric(coverageType);
    if (!selected) {
      *outStatus = SVCovNoCoverage;
      return TALOS_RT_OK;
    }
    cleanup.armed = true;

    talos::coverage::Database snapshot;
    {
      std::lock_guard<TalosContextMutex> lock(context->mutex);
      CoverageState *coverage = coverageState(context, false);
      if (!coverage || !coverage->finalized)
        return TALOS_RT_INVALID_LIFECYCLE;
      if (!(availableRunCoverage(*coverage) & selected->runFlag)) {
        cleanup.armed = false;
        *outStatus = SVCovNoCoverage;
        return TALOS_RT_OK;
      }
      status =
          makeSnapshot(context, *coverage, 0, context->schedulerTime, snapshot);
      if (status != TALOS_RT_OK)
        return status;
      retainPersistentMetric(snapshot, *selected);
    }
    talos::coverage::Diagnostic diagnostic;
    talos::coverage::Status writeStatus =
        talos::coverage::writeFileAtomically(path, snapshot, &diagnostic);
    if (writeStatus == talos::coverage::Status::OutOfMemory)
      return TALOS_RT_OUT_OF_MEMORY;
    *outStatus =
        writeStatus == talos::coverage::Status::Ok ? SVCovOK : SVCovError;
    cleanup.armed = writeStatus != talos::coverage::Status::Ok;
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH(const std::length_error &) {
    return TALOS_RT_OUT_OF_RESOURCES;
  }
}

extern "C" talos_rt_status talos_rt_v1_coverage_database_merge(
    talos_rt_context *context, int32_t coverageType, talos_rt_string_v1 name,
    int32_t *outStatus) {
  if (!context || !outStatus)
    return TALOS_RT_INVALID_ARGUMENT;
  *outStatus = SVCovError;
  TALOS_RT_TRY {
    if (!isValidSVCoverageType(coverageType))
      return TALOS_RT_OK;
    std::string path;
    talos_rt_status status = copyManagedCoverageString(name, path);
    if (status != TALOS_RT_OK)
      return status;
    if (path.empty())
      return TALOS_RT_OK;

    talos::coverage::Database incoming;
    talos::coverage::Diagnostic diagnostic;
    talos::coverage::Status readStatus =
        talos::coverage::readFile(path, incoming, {}, &diagnostic);
    if (readStatus == talos::coverage::Status::OutOfMemory)
      return TALOS_RT_OUT_OF_MEMORY;
    if (readStatus != talos::coverage::Status::Ok)
      return TALOS_RT_OK;

    std::lock_guard<TalosContextMutex> lock(context->mutex);
    CoverageState *coverage = coverageState(context, false);
    if (!coverage || !coverage->schema || !coverage->finalized)
      return TALOS_RT_INVALID_LIFECYCLE;
    if (incoming.schemaFingerprint != coverage->schema->schemaFingerprint)
      return TALOS_RT_OK;
    std::optional<PersistentCoverageMetric> selected =
        persistentCoverageMetric(coverageType);
    if (!selected || !(availableRunCoverage(*coverage) & selected->runFlag)) {
      *outStatus = SVCovNoCoverage;
      return TALOS_RT_OK;
    }
    bool containsMetric =
        std::any_of(incoming.runs.begin(), incoming.runs.end(),
                    [&](const talos::coverage::Run &run) {
                      return (run.flags & selected->runFlag) != 0;
                    });
    if (!containsMetric) {
      *outStatus = SVCovNoCoverage;
      return TALOS_RT_OK;
    }
    // IEEE 1800-2023 40.3.2.4 lets the saving simulation merge its own data
    // back, for example after resetting its counters. That slice joins the
    // loaded data under a run identity derived from this run's, so a second
    // merge of it is rejected like any other duplicate run.
    bool currentRunInitialized =
        std::any_of(coverage->runUUID.begin(), coverage->runUUID.end(),
                    [](uint8_t byte) { return byte != 0; });
    if (currentRunInitialized) {
      talos::coverage::UUID merged = coverage->runUUID;
      merged.back() ^= 0xff;
      for (talos::coverage::Run &run : incoming.runs)
        if (run.uuid == coverage->runUUID)
          run.uuid = merged;
      for (talos::coverage::Counter &counter : incoming.counters)
        if (counter.run == coverage->runUUID)
          counter.run = merged;
    }
    retainPersistentMetric(incoming, *selected);
    talos::coverage::Database combined = *coverage->schema;
    talos::coverage::Status canonicalStatus =
        talos::coverage::canonicalizeFunctionalConfigurations(combined,
                                                              &diagnostic);
    if (canonicalStatus != talos::coverage::Status::Ok)
      return mapCoverageStatus(canonicalStatus);
    talos::coverage::Status mergeStatus =
        mergePersistentMetricSlice(combined, incoming, *selected);
    if (mergeStatus == talos::coverage::Status::OutOfMemory)
      return TALOS_RT_OUT_OF_MEMORY;
    if (mergeStatus != talos::coverage::Status::Ok)
      return TALOS_RT_OK;
    coverage->schema =
        std::make_unique<talos::coverage::Database>(std::move(combined));
    coverage->constructionSchemas.reset();
    coverage->loadedConfigurationSchemas.reset();
    coverage->loadedData.reset();
    coverage->configurationIndexSchema = nullptr;
    *outStatus = SVCovOK;
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH(const std::length_error &) {
    return TALOS_RT_OUT_OF_RESOURCES;
  }
}

static talos_rt_status applyCoverageLoad(talos_rt_context *context,
                                         const char *path, uint64_t pathSize) {
  if (!context || !path || !pathSize || pathSize > SIZE_MAX)
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    std::string pathText(path, static_cast<size_t>(pathSize));
    talos::coverage::Database incoming;
    talos::coverage::Diagnostic diagnostic;
    talos::coverage::Status status =
        talos::coverage::readFile(pathText, incoming, {}, &diagnostic);
    if (status != talos::coverage::Status::Ok)
      return mapCoverageStatus(status);
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    CoverageState *coverage = coverageState(context, true);
    if (coverage->finalized) {
      uint64_t incomingLines = 0, incomingToggleBits = 0;
      if (!schemaCounts(incoming, incomingLines, incomingToggleBits) ||
          incomingLines != coverage->lineCount ||
          incomingToggleBits != coverage->toggleBitCount)
        return TALOS_RT_INVALID_DESIGN;
    }
    talos::coverage::Database combined;
    if (coverage->schema) {
      combined = *coverage->schema;
      status = talos::coverage::canonicalizeFunctionalConfigurations(
          combined, &diagnostic);
      if (status != talos::coverage::Status::Ok)
        return mapCoverageStatus(status);
      status = talos::coverage::merge(combined, incoming, false, &diagnostic);
      if (status != talos::coverage::Status::Ok) {
        std::fprintf(stderr, "error: coverage load failed%s%s%s%s\n",
                     diagnostic.field ? " in " : "",
                     diagnostic.field ? diagnostic.field : "",
                     diagnostic.detail.empty() ? "" : ": ",
                     diagnostic.detail.empty() ? ""
                                               : diagnostic.detail.c_str());
        return mapCoverageStatus(status);
      }
    } else {
      combined = std::move(incoming);
    }
    // Live instances are bound to an exact resolved configuration. Loading a
    // database while they exist may add runs but must not replace that schema.
    IndexSet<FunctionalCoverageTypeKey> retainedConfigurations;
    for (const auto &row : combined.functionalConfigurations)
      retainedConfigurations.insert({row.type, row.configuration});
    for (const auto &boundType : coverage->types) {
      if (!retainedConfigurations.count(boundType.first))
        return TALOS_RT_INVALID_DESIGN;
    }
    auto committedSchema =
        std::make_unique<talos::coverage::Database>(std::move(combined));
    coverage->schema = std::move(committedSchema);
    coverage->constructionSchemas.reset();
    coverage->loadedConfigurationSchemas.reset();
    coverage->loadedData.reset();
    coverage->configurationIndexSchema = nullptr;
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH(const std::length_error &) {
    return TALOS_RT_OUT_OF_RESOURCES;
  }
}

extern "C" talos_rt_status talos_rt_v1_coverage_load(talos_rt_context *context,
                                                     const char *path,
                                                     uint64_t pathSize) {
  return talos_rt_publish_coverage(context,
                                   applyCoverageLoad(context, path, pathSize));
}

extern "C" talos_rt_status talos_rt_v1_coverage_save(talos_rt_context *context,
                                                     const char *path,
                                                     uint64_t pathSize,
                                                     uint32_t runStatus,
                                                     uint64_t simulationTime) {
  if (!context || !path || !pathSize || pathSize > SIZE_MAX)
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    std::string pathText(path, static_cast<size_t>(pathSize));
    talos::coverage::Database snapshot;
    {
      std::lock_guard<TalosContextMutex> lock(context->mutex);
      CoverageState *coverage = coverageState(context, false);
      if (!coverage) {
        setLastErrorUnlocked(
            context,
            "failed to create coverage snapshot for '" + pathText +
                "': " + talos_rt_v1_status_string(TALOS_RT_INVALID_LIFECYCLE));
        return TALOS_RT_INVALID_LIFECYCLE;
      }
      talos_rt_status status =
          makeSnapshot(context, *coverage, runStatus, simulationTime, snapshot);
      if (status != TALOS_RT_OK) {
        setLastErrorUnlocked(
            context, "failed to create coverage snapshot for '" + pathText +
                         "': " + talos_rt_v1_status_string(status));
        return status;
      }
    }
    talos::coverage::Diagnostic diagnostic;
    talos::coverage::Status writeStatus =
        talos::coverage::writeFileAtomically(pathText, snapshot, &diagnostic);
    if (writeStatus != talos::coverage::Status::Ok) {
      std::string message = "failed to write coverage database '" + pathText +
                            "': " + talos::coverage::statusName(writeStatus);
      if (diagnostic.field) {
        message += " (";
        message += diagnostic.field;
        if (!diagnostic.detail.empty()) {
          message += ": ";
          message += diagnostic.detail;
        }
        message += ')';
      }
      setLastError(context, std::move(message));
    }
    return mapCoverageStatus(writeStatus);
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    TALOS_RT_TRY {
      setLastError(context,
                   "failed to create coverage snapshot: runtime allocation "
                   "failed");
    }
    TALOS_RT_CATCH_ALL {}
    return TALOS_RT_OUT_OF_MEMORY;
  }
  TALOS_RT_CATCH(const std::length_error &) {
    TALOS_RT_TRY {
      setLastError(context,
                   "failed to create coverage snapshot: resource limit "
                   "exceeded");
    }
    TALOS_RT_CATCH_ALL {}
    return TALOS_RT_OUT_OF_RESOURCES;
  }
}

extern "C" talos_rt_status
talos_rt_v1_coverage_snapshot(talos_rt_context *context, uint32_t runStatus,
                              uint64_t simulationTime) {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    std::string output;
    {
      std::lock_guard<TalosContextMutex> lock(context->mutex);
      CoverageState *coverage = coverageState(context, false);
      if (!coverage || coverage->dumpSuppressed)
        return TALOS_RT_OK;
      output = expandOutputPath(*coverage);
    }
    return talos_rt_v1_coverage_save(context, output.data(), output.size(),
                                     runStatus, simulationTime);
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    TALOS_RT_TRY {
      setLastError(context, "failed to prepare coverage output path: runtime "
                            "allocation failed");
    }
    TALOS_RT_CATCH_ALL {}
    return TALOS_RT_OUT_OF_MEMORY;
  }
  TALOS_RT_CATCH(const std::length_error &) {
    TALOS_RT_TRY {
      setLastError(context,
                   "failed to prepare coverage output path: resource limit "
                   "exceeded");
    }
    TALOS_RT_CATCH_ALL {}
    return TALOS_RT_OUT_OF_RESOURCES;
  }
}
