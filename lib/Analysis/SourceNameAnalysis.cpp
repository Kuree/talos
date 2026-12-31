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
SourceName substitute(const NameSummary::Binding &binding,
                      const SourceName &name) {
  SourceName result = binding.actual;
  if (binding.fixed)
    result.part = selectVariableRead(result.part, name.part);
  result.use = name.use;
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
      for (size_t i = 0, end = target.names.size(); i != end; ++i) {
        SourceName name = target.names[i];
        if (call.method && !name.writes())
          continue;
        auto arg = llvm::find_if(call.bindings, [&](const auto &binding) {
          return binding.formal == name.symbol;
        });
        if (arg != call.bindings.end()) {
          if (!arg->byRef && name.use != NameUse::Trigger)
            continue;
          name = substitute(*arg, name);
        } else if (target.locals.contains(name.symbol) ||
                   (!call.receiver.empty() &&
                    name.path.getValue().starts_with(call.receiver) &&
                    name.path.getValue()
                        .drop_front(call.receiver.size())
                        .starts_with(".")))
          continue;
        if (!name.writes()) {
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
  // Follow copies before dropping the local names. Each distinct trigger
  // enters this work list once, including for assignments between locals.
  if (!caller.copies.empty())
    for (size_t i = 0; i < caller.names.size(); ++i)
      if (caller.names[i].use == NameUse::Trigger)
        for (auto &binding : caller.copies)
          if (binding.formal == caller.names[i].symbol)
            caller.add(substitute(binding, caller.names[i]));
  return caller.names.size() != before;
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
