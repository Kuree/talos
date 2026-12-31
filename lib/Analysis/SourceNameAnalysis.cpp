//===- SourceNameAnalysis.cpp - Names across calls ----------------------===//

#include "talos/Analysis/SourceNameAnalysis.h"
#include "mlir/Analysis/DataFlowFramework.h"
#include "llvm/ADT/STLExtras.h"

using namespace mlir;
namespace talos::analysis {
VariableRead selectVariableRead(const VariableRead &base,
                                const VariableRead &read) {
  VariableRead result = base;
  SensitivityRead &joint = result.parts.back();
  const SensitivityRead &first = read.parts.front();
  joint.offset += first.offset;
  if (first.width != UINT64_MAX)
    joint.width = first.width;
  joint.toBits |= first.toBits;
  result.parts.append(read.parts.begin() + 1, read.parts.end());
  result.keys.append(read.keys);
  result.nothing |= read.nothing;
  return result;
}

void NameSummary::add(SourceName name) {
  if (!name.part.nothing && !llvm::is_contained(names, name))
    names.push_back(std::move(name));
}

namespace {
SourceName substitute(NameSummary &caller, const NameSummary::Binding &binding,
                      const SourceName &name) {
  SourceName result = binding.actual;
  // A select of a property is relative to the property, not its holder.
  // A watch on that property already covers all its bits.
  if (binding.fixed && !result.members)
    result.part = selectVariableRead(result.part, name.part);
  if (name.members) {
    result.through = name.through;
    if (result.members) {
      if (llvm::is_contained(result.through, result.source)) {
        caller.reports = true;
        result.part.nothing = true;
        return result;
      }
      result.through.push_back(result.source);
      SmallVector<Attribute> steps(result.members.getValue());
      llvm::append_range(steps, name.members);
      result.members = ArrayAttr::get(name.path.getContext(), steps);
    } else
      result.members = name.members;
  }
  result.use =
      name.writes() && !binding.fixed ? NameUse::PossibleWrite : name.use;
  result.sample = name.sample;
  return result;
}

// A write through a dispatched call excludes only the bits written by
// every implementation. Substitute the actuals before comparing the paths.
static std::optional<SourceName> commonWrite(const SourceName &x,
                                             const SourceName &y) {
  if (x.path != y.path || x.symbol != y.symbol)
    return {};
  unsigned depth = std::min(x.part.keys.size(), y.part.keys.size());
  for (unsigned i = 0; i < depth; ++i)
    if (x.part.keys[i] != y.part.keys[i] ||
        x.part.parts[i].offset != y.part.parts[i].offset)
      return {};
  auto a = x.part.parts[depth], b = y.part.parts[depth];
  uint64_t low = std::max(a.offset, b.offset);
  auto end = [](SensitivityRead bits) {
    return bits.width == UINT64_MAX ? UINT64_MAX : bits.offset + bits.width;
  };
  uint64_t high = std::min(end(a), end(b));
  if (low >= high)
    return {};
  auto result = x.part.keys.size() >= y.part.keys.size() ? x : y;
  result.part.parts[depth] = {low, high - low};
  if (x.use == NameUse::Nonblocking || y.use == NameUse::Nonblocking)
    result.use = NameUse::Nonblocking;
  return result;
}

// The actual of a value formal is read on entry, independently of which
// parts of the copy are used. An event copy still denotes the same event.
bool transfer(NameSummary &caller) {
  size_t before = caller.names.size();
  bool reported = caller.reports;
  for (auto &dispatch : caller.calls) {
    SmallVector<SourceName, 0> common;
    SmallVector<SourceName, 0> writes;
    unsigned alternative = 0;
    for (auto [index, call] : llvm::enumerate(dispatch)) {
      if (index && !call.sameAlternative) {
        common = std::move(writes);
        writes.clear();
        ++alternative;
      }
      auto &target = *call.callee;
      caller.reports |= target.reports;
      for (size_t i = 0, end = target.names.size(); i != end; ++i) {
        SourceName name = target.names[i];
        if (call.method && !name.mayWrite())
          continue;
        auto arg = llvm::find_if(call.bindings, [&](const auto &binding) {
          return binding.formal == name.symbol;
        });
        if (arg != call.bindings.end()) {
          if (!arg->byRef && name.use != NameUse::Trigger)
            continue;
          name = substitute(caller, *arg, name);
        } else if (target.locals.contains(name.symbol))
          continue;
        else if (!call.receiver.empty() &&
                 name.path.getValue().starts_with(call.receiver) &&
                 name.path.getValue()
                     .drop_front(call.receiver.size())
                     .starts_with(".")) {
          if (!call.interfaceHandle)
            continue;
          auto receiver = *call.interfaceHandle;
          SmallVector<Attribute> steps;
          if (receiver.members)
            llvm::append_range(steps, receiver.members);
          auto member =
              name.path.getValue().drop_front(call.receiver.size() + 1);
          steps.push_back(StringAttr::get(
              name.path.getContext(), call.interfaceKey.getValue() + member));
          if (name.members)
            llvm::append_range(steps, name.members);
          receiver.members = ArrayAttr::get(name.path.getContext(), steps);
          receiver.use = name.use;
          name = std::move(receiver);
        }
        // An index can name a value formal even when the array is
        // external. Carry each original name and its current binding
        // through the call, just as for an event passed by value.
        if (name.members && !call.bindings.empty()) {
          SmallVector<Attribute> steps(name.members.getValue());
          for (Attribute &step : steps)
            if (auto index = dyn_cast<ArrayAttr>(step);
                index && index.size() > 1) {
              SmallVector<Attribute> names(index.getValue());
              for (unsigned j = 2; j < names.size(); j += 2)
                for (auto &binding : call.bindings)
                  if (binding.formal && binding.actual.part.isWhole() &&
                      !binding.actual.members &&
                      binding.formal->getAttr("hierarchical_name") ==
                          names[j]) {
                    names[j] = binding.actual.path;
                    break;
                  }
              step = ArrayAttr::get(step.getContext(), names);
            }
          name.members = ArrayAttr::get(name.path.getContext(), steps);
        }
        if (name.use == NameUse::PossibleWrite) {
          caller.add(std::move(name));
        } else if (!name.writes()) {
          // The same helper can also have a live call in this procedure.
          // Attach the site after binding its ref arguments (16.9.3).
          if (call.history) {
            name.use = NameUse::Sample;
            name.sample = call.history;
          }
          caller.add(std::move(name));
        } else if (!alternative)
          writes.push_back(std::move(name));
        else
          for (auto &previous : common)
            if (auto part = commonWrite(previous, name))
              writes.push_back(std::move(*part));
      }
    }
    for (auto &name : writes)
      caller.add(std::move(name));
  }
  // Follow event and object copies before dropping the local names.
  if (!caller.copies.empty())
    for (size_t i = 0; i < caller.names.size(); ++i)
      if (caller.names[i].use == NameUse::Trigger || caller.names[i].members)
        for (auto &binding : caller.copies)
          if (binding.formal == caller.names[i].symbol)
            caller.add(substitute(caller, binding, caller.names[i]));
  return caller.names.size() != before || reported != caller.reports;
}

struct Names : AnalysisState {
  using AnalysisState::AnalysisState;
  NameSummary *summary = nullptr;
  void print(raw_ostream &os) const override {
    os << (summary ? summary->names.size() : 0) << " names";
  }
};

class RecursiveNames : public DataFlowAnalysis {
public:
  RecursiveNames(DataFlowSolver &solver, ArrayRef<NameSummary *> functions)
      : DataFlowAnalysis(solver), functions(functions) {}
  LogicalResult initialize(Operation *) override {
    for (auto *fn : functions)
      getOrCreate<Names>(getProgramPointBefore(fn->source))->summary = fn;
    for (auto *fn : functions)
      if (failed(visit(getProgramPointBefore(fn->source))))
        return failure();
    return success();
  }
  LogicalResult visit(ProgramPoint *point) override {
    auto *state = getOrCreate<Names>(point);
    for (auto &dispatch : state->summary->calls)
      for (auto &call : dispatch)
        (void)getOrCreateFor<Names>(point,
                                    getProgramPointBefore(call.callee->source));
    if (transfer(*state->summary))
      propagateIfChanged(state, ChangeResult::Change);
    return success();
  }

private:
  ArrayRef<NameSummary *> functions;
};
} // namespace

LogicalResult resolveSourceNames(Operation *root,
                                 ArrayRef<NameSummary *> functions) {
  llvm::DenseSet<NameSummary *> seen, done;
  auto visit = [&](auto &&self, NameSummary *fn) -> bool {
    if (!seen.insert(fn).second)
      return done.contains(fn);
    for (auto &dispatch : fn->calls)
      for (auto &call : dispatch)
        if (!self(self, call.callee))
          return false;
    transfer(*fn);
    done.insert(fn);
    return true;
  };
  for (auto *fn : functions)
    if (!visit(visit, fn)) {
      DataFlowSolver solver;
      solver.load<RecursiveNames>(functions);
      return solver.initializeAndRun(root);
    }
  return success();
}
} // namespace talos::analysis
