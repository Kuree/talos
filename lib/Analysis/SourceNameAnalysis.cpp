//===- SourceNameAnalysis.cpp - Names across calls ----------------------===//

#include "talos/Analysis/SourceNameAnalysis.h"
#include "mlir/Analysis/DataFlowFramework.h"
#include "llvm/ADT/Hashing.h"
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
  if (name.part.nothing)
    return;
  size_t h = llvm::hash_combine(
      name.symbol, name.path.getAsOpaquePointer(), name.use, name.deferred,
      name.readKind, name.sampleContext, name.sample, name.part.parts.size(),
      name.part.keys.size(), name.members.getAsOpaquePointer());
  for (const SensitivityRead &part : name.part.parts)
    h = llvm::hash_combine(h, part.offset, part.width, part.toBits);
  for (Attribute key : name.part.keys)
    h = llvm::hash_combine(h, key.getAsOpaquePointer());
  uint32_t &head = nameBuckets[h];
  for (uint32_t cur = head; cur; cur = nameChain[cur - 1])
    if (names[cur - 1] == name)
      return;
  uint32_t idx = static_cast<uint32_t>(names.size());
  names.push_back(std::move(name));
  nameChain.push_back(head);
  head = idx + 1;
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
    // A select through a copied field is relative to that field. Without a
    // path to the receiver, the name keeps an empty root and its members.
    if (result.members ? (binding.fixed && !name.part.isWhole()) ||
                             llvm::is_contained(name.through, result.source)
                       : !binding.fixed) {
      caller.complete = false;
      result.symbol = caller.source;
      result.path = StringAttr::get(name.path.getContext(), "");
      result.part = {};
      result.members = name.members;
    } else if (result.members) {
      result.through.push_back(result.source);
      SmallVector<Attribute> steps(result.members.getValue());
      llvm::append_range(steps, name.members);
      result.members = ArrayAttr::get(name.path.getContext(), steps);
    } else
      result.members = name.members;
  } else if (result.members &&
             isa<ArrayAttr, UnitAttr>(result.members.getValue().back())) {
    auto steps = result.members.getValue();
    while (!steps.empty() && isa<ArrayAttr, UnitAttr>(steps.back()))
      steps = steps.drop_back();
    result.members = steps.empty()
                         ? ArrayAttr()
                         : ArrayAttr::get(result.path.getContext(), steps);
  }
  result.use =
      name.writes() && !binding.fixed ? NameUse::PossibleWrite : name.use;
  result.deferred = name.mayWrite() && name.deferred;
  if (name.mayWrite()) {
    result.readKind = sim::WaitReadKind::Variable;
    result.sampleContext = sim::WaitSampleContext::Live;
    result.sample = nullptr;
    return result;
  }
  if (name.readKind == sim::WaitReadKind::Trigger)
    result.readKind = sim::WaitReadKind::Trigger;
  if (name.sampleContext != sim::WaitSampleContext::Live &&
      result.sampleContext == sim::WaitSampleContext::Live) {
    result.sampleContext = name.sampleContext;
    result.sample = name.sample;
  }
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
  result.deferred = x.deferred || y.deferred;
  return result;
}

// The actual of a value formal is read on entry, independently of which
// parts of the copy are used. An event copy still denotes the same event.
bool transfer(NameSummary &caller) {
  size_t before = caller.names.size();
  auto flags = [&] {
    return std::tuple(caller.complete, caller.writesUnnamed,
                      caller.defersUnnamed);
  };
  auto oldFlags = flags();
  for (auto &dispatch : caller.calls) {
    SmallVector<SourceName, 0> common;
    SmallVector<SourceName, 0> writes;
    unsigned alternative = 0;
    // Only the first call of an alternative has no sameAlternative mark.
    bool multipleAlternatives =
        dispatch.mayDoNothing || llvm::count_if(dispatch, [](const auto &call) {
                                   return !call.sameAlternative;
                                 }) > 1;
    for (size_t index = 0; index < dispatch.size(); ++index) {
      auto &call = dispatch[index];
      if (index && !call.sameAlternative) {
        common = std::move(writes);
        writes.clear();
        ++alternative;
      }
      auto &target = *call.callee;
      caller.complete &= target.complete;
      (call.deferred ? caller.defersUnnamed : caller.writesUnnamed) |=
          target.writesUnnamed;
      caller.defersUnnamed |= target.defersUnnamed;
      for (size_t i = 0, end = target.names.size(); i != end; ++i) {
        SourceName name = target.names[i];
        if (call.method && !name.mayWrite())
          continue;
        name.deferred |= call.deferred && name.mayWrite();
        auto emit = [&](SourceName item) {
          // An index can name a value formal even when the array is
          // external. Carry each original name and its current binding
          // through the call, just as for an event passed by value.
          if (item.members && !call.bindings.empty()) {
            SmallVector<Attribute> steps(item.members.getValue());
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
                      names[j] =
                          binding.actual.path
                              ? Attribute(binding.actual.path)
                              : binding.actual.source->getAttr("node_id");
                      break;
                    }
                step = ArrayAttr::get(step.getContext(), names);
              }
            item.members = ArrayAttr::get(item.path.getContext(), steps);
          }
          if (item.use == NameUse::PossibleWrite) {
            caller.add(std::move(item));
          } else if (!item.writes()) {
            // The same helper can also have a live call in this procedure.
            // Attach the enclosing history context after binding its ref
            // arguments (16.9.3).
            if (call.history) {
              item.sampleContext = call.sampleContext;
              item.sample = call.history;
            }
            caller.add(std::move(item));
          } else {
            // A write made by only some dispatch alternatives does not exclude
            // reads, but may still store to a watched input (9.2.2.2.1).
            if (multipleAlternatives) {
              SourceName possible = item;
              possible.use = NameUse::PossibleWrite;
              caller.add(std::move(possible));
            }
            // Where a call can also run nothing, no write is common to all
            // that it can run.
            if (dispatch.mayDoNothing)
              return;
            if (!alternative)
              writes.push_back(std::move(item));
            else
              for (auto &previous : common)
                if (auto part = commonWrite(previous, item))
                  writes.push_back(std::move(*part));
          }
        };
        bool bound = false;
        for (const auto &binding : call.bindings) {
          if (binding.formal != name.symbol)
            continue;
          bound = true;
          if (!binding.actual.path ||
              (!binding.byRef && !name.isTrigger() && !name.members))
            continue;
          emit(substitute(caller, binding, name));
        }
        if (bound)
          continue;
        if (target.locals.contains(name.symbol)) {
          // The local itself goes away. A handle read through it may
          // still denote a live object (13.5.1).
          if (name.members || name.isTrigger())
            caller.complete = false;
          continue;
        }
        if (!call.receiver.empty() &&
            name.path.getValue().starts_with(call.receiver) &&
            name.path.getValue()
                .drop_front(call.receiver.size())
                .starts_with(".")) {
          // The list has no variable of the interface that a handle selects,
          // but the block can also read the same variable by its own name.
          // A drive of a clocking block writes its signal later (14.16).
          if (!call.interfaceHandle) {
            if (name.mayWrite() &&
                name.readKind != sim::WaitReadKind::ClockingInput)
              (name.deferred ? caller.defersUnnamed : caller.writesUnnamed) =
                  true;
            continue;
          }
          // The handle does not name a variable of an interface inside of the
          // selected one. The callee is that of one instance.
          auto isBody = [&](Operation *op) {
            return op->getName() == call.interfaceBody->getName();
          };
          Operation *body = name.symbol;
          while (body && !isBody(body))
            body = body->getParentOp();
          if (body != call.interfaceBody) {
            emit(std::move(name));
            continue;
          }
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
          receiver.deferred = name.deferred;
          receiver.readKind = name.readKind;
          name = std::move(receiver);
        }
        emit(std::move(name));
      }
    }
    for (auto &name : writes)
      caller.add(std::move(name));
  }
  // Follow event and object copies before dropping the local names.
  if (!caller.copies.empty())
    for (size_t i = 0; i < caller.names.size(); ++i)
      if (caller.names[i].isTrigger() || caller.names[i].members)
        for (auto &binding : caller.copies)
          if (binding.formal == caller.names[i].symbol)
            caller.add(substitute(caller, binding, caller.names[i]));
  return caller.names.size() != before || oldFlags != flags();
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
