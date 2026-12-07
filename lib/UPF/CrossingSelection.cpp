#include "CrossingSelection.h"
#include "talos/Frontend/UPF.h"
#include "llvm/ADT/STLExtras.h"
#include <optional>

using namespace mlir;
using llvm::StringRef;

namespace talos::upf_detail {
namespace {

bool matches(upf::CrossingSelectorAttr selector, StringRef instance,
             StringRef port) {
  return selector.getPath().getValue() ==
         (selector.getPort() ? port : instance);
}

std::optional<unsigned> rank(upf::IsolationStrategyAttr rule,
                             StringRef instance, StringRef port) {
  auto granularity =
      crossingGranularity(rule.getElements(), rule.getExcluded(), instance, port);
  if (!granularity)
    return std::nullopt;
  // IEEE 1801-2018 5.7.4 (upf.txt:4379-4400): compare granularity
  // before command options. At the same level -no_isolation wins.
  return *granularity * 2 + rule.getNoIsolation();
}
} // namespace

std::optional<unsigned> crossingGranularity(ArrayAttr elements,
                                            ArrayAttr excluded,
                                            StringRef instance,
                                            StringRef port) {
  auto applies = [&](upf::CrossingSelectorAttr selector) {
    return matches(selector, instance, port);
  };
  if (llvm::any_of(excluded.getAsRange<upf::CrossingSelectorAttr>(), applies))
    return std::nullopt;
  if (!elements)
    return 0;
  unsigned granularity = 0;
  for (auto selector : elements.getAsRange<upf::CrossingSelectorAttr>())
    if (applies(selector))
      granularity = std::max(granularity, selector.getPort() ? 2u : 1u);
  if (!granularity)
    return std::nullopt;
  return granularity;
}

bool hasIsolation(upf::UPFDomainOp domain) {
  if (domain.getIsolationControl())
    return true;
  auto rules = domain.getIsolationStrategiesAttr();
  return rules && llvm::any_of(
                      rules.getAsRange<upf::IsolationStrategyAttr>(),
                      [](auto rule) { return !rule.getNoIsolation(); });
}

SmallVector<upf::IsolationStrategyAttr>
isolationStrategies(upf::UPFDomainOp domain) {
  if (auto rules = domain.getIsolationStrategiesAttr())
    return llvm::to_vector(rules.getAsRange<upf::IsolationStrategyAttr>());
  auto control = domain.getIsolationControlAttr();
  if (!control)
    return {};
  auto *context = domain.getContext();
  auto name = domain.getIsolationNameAttr();
  return {upf::IsolationStrategyAttr::get(
      context, name ? name : domain.getSymNameAttr(), domain.getIsolationTopAttr(),
      control, {}, ArrayAttr::get(context, {}), domain.getIsolationSuppliesAttr(),
      false, domain.getIsolationHigh(), domain.getIsolationDiffSupplyOnly(),
      domain.getIsolationUseFunctionalEquivalence(),
      domain.getIsolationLatchClamp().value_or(false), domain.getClamp())};
}

FailureOr<upf::IsolationStrategyAttr> selectIsolation(
    upf::UPFDomainOp domain, ArrayRef<upf::IsolationStrategyAttr> rules,
    StringRef instance, StringRef port,
    llvm::function_ref<FailureOr<bool>(upf::IsolationStrategyAttr)> applies) {
  unsigned highest = 0;
  upf::IsolationStrategyAttr selected, tied;
  for (auto rule : rules) {
    auto level = rank(rule, instance, port);
    if (!level || (selected && *level < highest))
      continue;
    auto enabled = applies(rule);
    if (failed(enabled))
      return failure();
    if (!*enabled)
      continue;
    if (selected && *level == highest) {
      tied = rule;
      continue;
    }
    selected = rule;
    tied = {};
    highest = *level;
  }
  // IEEE 1801-2018 6.45 (upf.txt:10107-10120) requires a unique
  // winner even if competing strategies both specify -no_isolation.
  // If the winner excludes isolation, leave the crossing intact.
  if (tied)
    return domain.emitError("isolation precedence is ambiguous for ")
           << port << ": " << selected.getName().getValue() << " and "
           << tied.getName().getValue();
  return selected && selected.getNoIsolation() ? upf::IsolationStrategyAttr{}
                                               : selected;
}

FailureOr<upf::RepeaterStrategyAttr> selectRepeater(
    upf::UPFDomainOp domain, StringRef instance, StringRef port) {
  auto rules = domain.getRepeaterStrategiesAttr();
  upf::RepeaterStrategyAttr selected, tied;
  if (!rules)
    return selected;
  unsigned highest = 0;
  for (auto rule : rules.getAsRange<upf::RepeaterStrategyAttr>()) {
    auto granularity = crossingGranularity(
        rule.getElements(), rule.getExcluded(), instance, port);
    if (!granularity || (selected && highest > *granularity))
      continue;
    if (selected && highest == *granularity) {
      tied = rule;
      continue;
    }
    highest = *granularity;
    selected = rule;
    tied = {};
  }
  // IEEE 1801-2018 6.49 (upf.txt:11402-11413) requires unique repeater intent.
  if (tied)
    return domain.emitError("repeater precedence is ambiguous for ")
           << port << ": " << selected.getName().getValue() << " and "
           << tied.getName().getValue();
  return selected;
}

bool potentiallyIsolated(upf::UPFDomainOp domain, StringRef instance,
                         StringRef port) {
  auto rules = domain.getIsolationStrategiesAttr();
  if (!rules)
    return bool(domain.getIsolationControl());
  auto entries = rules.getAsRange<upf::IsolationStrategyAttr>();
  for (auto rule : entries) {
    auto level = rank(rule, instance, port);
    if (!level || rule.getNoIsolation())
      continue;
    // At this point only selectors are known. A stronger exclusion is
    // conclusive when whenever the positive supply filter passes, so
    // does the exclusion's filter.
    bool excluded = llvm::any_of(entries, [&](auto other) {
      auto otherLevel = rank(other, instance, port);
      if (!otherLevel || !other.getNoIsolation() || *otherLevel <= *level)
        return false;
      return !other.getDiffSupplyOnly() ||
             (rule.getDiffSupplyOnly() && rule.getTop() == other.getTop() &&
              rule.getUseFunctionalEquivalence() ==
                  other.getUseFunctionalEquivalence());
    });
    if (!excluded)
      return true;
  }
  return false;
}

} // namespace talos::upf_detail

bool talos::mayRequireUPFOutputBoundary(upf::UPFDomainOp domain,
                                       StringRef instance, StringRef port) {
  if (upf_detail::potentiallyIsolated(domain, instance, port))
    return true;
  auto repeaters = domain.getRepeaterStrategiesAttr();
  return repeaters && llvm::any_of(
      repeaters.getAsRange<upf::RepeaterStrategyAttr>(), [&](auto rule) {
        return upf_detail::crossingGranularity(rule.getElements(),
                                               rule.getExcluded(), instance,
                                               port).has_value();
      });
}
