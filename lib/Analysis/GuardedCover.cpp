//===- GuardedCover.cpp - State a guarded copy may assume known ----------===//

#include "talos/Analysis/GuardedCover.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"

#include "llvm/ADT/STLExtras.h"

using namespace mlir;

namespace talos::analysis {

GuardedCover::GuardedCover(ArrayRef<Range> ranges) {
  for (const Range &range : ranges)
    if (range.width && range.low <= UINT64_MAX - range.width)
      roots[{static_cast<unsigned>(range.resource), range.descriptor}]
          .push_back({range.low, range.low + range.width});
  for (auto &[key, intervals] : roots) {
    llvm::sort(intervals);
    SmallVector<Interval, 2> merged;
    for (Interval interval : intervals)
      if (!merged.empty() && interval.first <= merged.back().second)
        merged.back().second = std::max(merged.back().second, interval.second);
      else
        merged.push_back(interval);
    intervals = std::move(merged);
  }
}

SmallVector<std::array<uint64_t, 4>> GuardedCover::getRanges() const {
  SmallVector<std::array<uint64_t, 4>> ranges;
  for (const auto &[key, intervals] : roots)
    for (Interval interval : intervals)
      ranges.push_back({key.first, key.second, interval.first,
                        interval.second - interval.first});
  llvm::sort(ranges);
  return ranges;
}

DenseI64ArrayAttr GuardedCover::encode(MLIRContext *context) const {
  SmallVector<int64_t> encoded;
  for (const auto &range : getRanges())
    for (uint64_t value : range)
      encoded.push_back(static_cast<int64_t>(value));
  return DenseI64ArrayAttr::get(context, encoded);
}

GuardedCover GuardedCover::decode(DenseI64ArrayAttr encoded) {
  if (!encoded || encoded.size() % 4)
    return {};
  SmallVector<Range> ranges;
  ArrayRef<int64_t> values = encoded.asArrayRef();
  for (size_t index = 0; index != values.size(); index += 4)
    ranges.push_back(
        {static_cast<schedule::ComputeResourceKind>(values[index]),
         static_cast<uint64_t>(values[index + 1]),
         static_cast<uint64_t>(values[index + 2]),
         static_cast<uint64_t>(values[index + 3])});
  return GuardedCover(ranges);
}

GuardedCover GuardedCover::getState(sim::SimFuncOp function) {
  return decode(schedule::get<schedule::Field::EvalKnownState>(function));
}

GuardedCover GuardedCover::getPathState(sim::SimFuncOp function) {
  return decode(schedule::get<schedule::Field::EvalKnownPathState>(function));
}

void GuardedCover::setState(sim::SimFuncOp function,
                            const GuardedCover &cover) {
  schedule::set<schedule::Field::EvalKnownState>(
      function, cover.encode(function.getContext()));
}

void GuardedCover::setPathState(sim::SimFuncOp function,
                                const GuardedCover &cover) {
  schedule::set<schedule::Field::EvalKnownPathState>(
      function, cover.encode(function.getContext()));
}

bool GuardedCover::contains(schedule::ComputeResourceKind resource,
                            uint64_t descriptor, uint64_t low,
                            uint64_t width) const {
  auto found = roots.find({static_cast<unsigned>(resource), descriptor});
  if (found == roots.end() || !width || low > UINT64_MAX - width)
    return false;
  const auto &intervals = found->second;
  // The last interval that starts at or before `low`.
  auto next = llvm::partition_point(
      intervals, [&](Interval interval) { return interval.first <= low; });
  return next != intervals.begin() && low + width <= std::prev(next)->second;
}

bool GuardedCover::contains(Operation *access, Value reference,
                            const HandleDataflowResult &handles,
                            const AccessFootprintAnalysis *footprints) const {
  if (roots.empty())
    return false;
  auto found = handles.facts.find(reference);
  if (found == handles.facts.end() || !found->second.descriptor)
    return false;
  const HandleFact &fact = found->second;
  if (contains(fact.resource, *fact.descriptor, fact.low,
               fact.width ? fact.width : fact.rootWidth))
    return true;
  const auto *ranges =
      footprints ? footprints->lookup(access, reference) : nullptr;
  return ranges && llvm::all_of(*ranges, [&](auto range) {
           return contains(fact.resource, *fact.descriptor, range.first,
                           range.second);
         });
}

void GuardedCover::intersect(const GuardedCover &other) {
  SmallVector<Range> common;
  for (const auto &[key, intervals] : roots) {
    auto found = other.roots.find(key);
    if (found == other.roots.end())
      continue;
    for (Interval lhs : intervals)
      for (Interval rhs : found->second) {
        uint64_t low = std::max(lhs.first, rhs.first);
        uint64_t end = std::min(lhs.second, rhs.second);
        if (low < end)
          common.push_back(
              {static_cast<schedule::ComputeResourceKind>(key.first),
               key.second, low, end - low});
      }
  }
  *this = GuardedCover(common);
}

} // namespace talos::analysis
