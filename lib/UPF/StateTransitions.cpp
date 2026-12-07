#include "StateTransitions.h"
#include "mlir/Dialect/Arith/IR/Arith.h"
#include "llvm/ADT/SmallSet.h"

namespace talos::upf_detail {
namespace {

using Endpoints = std::pair<unsigned, unsigned>;

struct TransitionMonitor {
  OpBuilder &builder;
  upf::UPFStateTransitionsOp catalog;
  Location location;
  Value context;
  ArrayRef<PowerStateActivity> states;
  bool allowUndefined;
  llvm::function_ref<Descriptor(Location, StringRef, Type)> storage;
  llvm::function_ref<void(Value, StringRef, StringRef)> report;
  IntegerType stateType;
  llvm::StringMap<unsigned> indices;
  SmallVector<APInt> ancestors;
  Value oldActive, newActive, oldCurrent, newCurrent, changed;

  TransitionMonitor(
      OpBuilder &builder, upf::UPFStateTransitionsOp catalog, Value context,
      ArrayRef<PowerStateActivity> states, bool allowUndefined,
      llvm::function_ref<Descriptor(Location, StringRef, Type)> storage,
      llvm::function_ref<void(Value, StringRef, StringRef)> report)
      : builder(builder), catalog(catalog), location(catalog.getLoc()),
        context(context), states(states), allowUndefined(allowUndefined),
        storage(storage), report(report),
        stateType(builder.getIntegerType(states.size())) {
    for (auto [index, state] : llvm::enumerate(states))
      indices.try_emplace(state.name, index);
    for (const auto &state : states) {
      APInt mask = stateMask();
      auto parent = state.abstractState;
      while (!parent.empty()) {
        unsigned index = indices.find(parent)->second;
        mask.setBit(index);
        parent = states[index].abstractState;
      }
      ancestors.push_back(mask);
    }
  }

  APInt stateMask() const { return APInt(states.size(), 0); }

  Value constant(APInt mask) {
    return arith::ConstantOp::create(builder, location,
                                    builder.getIntegerAttr(stateType, mask));
  }
  Value flag(bool value) {
    return arith::ConstantIntOp::create(builder, location, value, 1);
  }
  Value either(Value left, Value right) {
    return arith::OrIOp::create(builder, location, left, right);
  }
  Value both(Value left, Value right) {
    return arith::AndIOp::create(builder, location, left, right);
  }
  Value negate(Value value) {
    Value one = flag(true);
    return arith::XOrIOp::create(builder, location, value, one);
  }
  Value different(Value left, Value right) {
    return arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                 left, right);
  }

  Value history(StringRef suffix, Type type) {
    Descriptor cell;
    {
      OpBuilder::InsertionGuard guard(builder);
      auto name = (Twine("__upf_states.") + catalog.getObject() + suffix).str();
      cell = storage(location, name, type);
    }
    return handle(builder, location, context, cell);
  }

  Value intersects(Value bits, APInt mask) {
    Value filter = constant(mask);
    Value common = both(bits, filter);
    Value zero = constant(stateMask());
    return different(common, zero);
  }

  Value contains(Value bits, unsigned index) {
    auto mask = stateMask();
    mask.setBit(index);
    return intersects(bits, mask);
  }

  Value pack(Value PowerStateActivity::*member) {
    Value bits = constant(stateMask());
    for (auto [index, state] : llvm::enumerate(states)) {
      Value bit = arith::ExtUIOp::create(builder, location, stateType,
                                         state.*member);
      Value offset = constant(APInt(states.size(), index));
      Value positioned = arith::ShLIOp::create(builder, location, bit, offset);
      bits = either(bits, positioned);
    }
    return bits;
  }

  void sample() {
    Value activeRef = history(".previous", stateType);
    oldActive = load(builder, location, activeRef);
    newActive = pack(&PowerStateActivity::active);
    store(builder, location, activeRef, newActive);

    bool complete = catalog.getComplete();
    bool hasRefinement = llvm::any_of(
        ancestors, [](const APInt &mask) { return !mask.isZero(); });
    if (!complete && !hasRefinement)
      return;
    Value candidates = pack(&PowerStateActivity::current);
    auto errorMask = stateMask();
    errorMask.setBit(indices.find("ERROR")->second);
    Value error = constant(errorMask);
    Value conflicting = intersects(candidates, errorMask);
    newCurrent = arith::SelectOp::create(builder, location, conflicting, error,
                                          candidates);
    if (!complete)
      return;
    Value currentRef = history(".current", stateType);
    oldCurrent = load(builder, location, currentRef);
    store(builder, location, currentRef, newCurrent);

    // Supply sets always have OFF as a fallback, while a group without a
    // matching state has UNDEFINED (upf.txt:14374-14383). Zero is strictly
    // the history sentinel before the first stable observation.
    Value zero = constant(stateMask());
    Value initialized = different(oldCurrent, zero);
    Value moved = different(oldCurrent, newCurrent);
    changed = both(initialized, moved);
  }

  SmallVector<Endpoints> endpoints(upf::StateTransitionAttr row) {
    auto index = [&](Attribute attr) {
      return indices.find(cast<StringAttr>(attr).getValue())->second;
    };
    llvm::SmallSet<Endpoints, 8> seen;
    SmallVector<Endpoints> pairs;
    auto add = [&](unsigned from, unsigned to) {
      if (from != to && seen.insert({from, to}).second)
        pairs.emplace_back(from, to);
    };
    for (auto source : row.getFrom())
      for (auto destination : row.getTo())
        add(index(source), index(destination));
    for (auto pair : row.getPaired().getAsRange<ArrayAttr>())
      add(index(pair[0]), index(pair[1]));
    return pairs;
  }

  Value directlyOccurs(Endpoints pair, const APInt &allowed) {
    auto [from, to] = pair;
    Value before = contains(oldActive, from);
    Value after = contains(newActive, to);
    Value changedMembership;
    // IEEE 1801-2018 9.4 (upf.txt:14428-14441): climbing to an
    // abstraction is departure from the refinement. For the other
    // directions the destination must become active.
    if (ancestors[from][to]) {
      Value present = contains(newActive, from);
      changedMembership = negate(present);
    } else {
      Value present = contains(oldActive, to);
      changedMembership = negate(present);
    }
    Value sourceAndDestination = both(before, after);
    Value occurrence = both(sourceAndDestination, changedMembership);
    if (ancestors[from][to] && !allowed.isZero()) {
      // An intermediate refinement of the destination already activates
      // that destination, but does not constitute a direct transition.
      Value inGap = intersects(newCurrent, allowed);
      Value outsideGap = negate(inGap);
      occurrence = both(occurrence, outsideGap);
    }
    if (!catalog.getComplete())
      return occurrence;

    // Recover a declared transition out of ERROR even when the surviving
    // active state was already a member during the overlap.
    if (states[from].name == "ERROR") {
      Value source = contains(oldCurrent, from);
      Value destination = contains(newCurrent, to);
      Value actual = both(source, destination);
      occurrence = either(occurrence, actual);
    }
    return occurrence;
  }

  APInt intermediates(Endpoints pair) {
    auto [from, to] = pair;
    auto allowed = stateMask();
    bool refining = ancestors[to][from];
    bool related = refining || ancestors[from][to];
    // Project reading of IEEE 1801-2018 6.7 and 9.4: 6.7 (upf.txt:
    // 5612-5632) explicitly allows strictly intermediate refinements in
    // either direction, although 9.4's related-state sequences omit them
    // (14428-14436). 9.4's general rule (14405-14409) qualifies UNDEFINED
    // with an incomplete power-state catalog. Apply both provisions.
    if (related) {
      unsigned refined = refining ? to : from;
      unsigned abstract = refining ? from : to;
      for (unsigned index = 0; index != states.size(); ++index)
        if (ancestors[refined][index] && ancestors[index][abstract])
          allowed.setBit(index);
    } else {
      allowed = ancestors[from] | ancestors[to];
    }
    if (allowUndefined)
      allowed.setBit(indices.find("UNDEFINED")->second);
    allowed.clearBit(from);
    allowed.clearBit(to);
    return allowed;
  }

  struct InFlight {
    unsigned source;
    Value cell, pending, continuation;
  };

  InFlight follow(Endpoints pair, const APInt &allowed, Value &occurrence) {
    auto [from, to] = pair;
    auto suffix = (Twine(".path.") + Twine(from) + "." + Twine(to)).str();
    Value cell = history(suffix, builder.getI1Type());
    Value pending = load(builder, location, cell);
    Value inGap = intersects(newCurrent, allowed);
    Value destination = contains(newActive, to);
    Value outsideGap = negate(inGap);
    Value atDestination = both(destination, outsideGap);
    Value completed = both(pending, atDestination);
    occurrence = either(occurrence, completed);
    Value before = contains(oldActive, from);
    if (!ancestors[from][to]) {
      // A path towards a refinement cannot start when that refinement
      // was already active. This distinguishes descending from returning
      // through the same intermediate state (upf.txt:14428-14441).
      Value alreadyThere = contains(oldActive, to);
      Value notYetThere = negate(alreadyThere);
      before = both(before, notYetThere);
    }
    Value departing = both(before, changed);
    Value candidate = either(pending, departing);
    Value continuation = both(candidate, inGap);
    return {from, cell, pending, continuation};
  }

  struct Progress {
    Value pending, continuing, finished;
  };

  void run() {
    sample();
    SmallVector<InFlight> paths;
    Value none = flag(false);
    SmallVector<Progress> progress(states.size(), Progress{none, none, none});
    llvm::SmallSet<Endpoints, 8> legalPairs;
    Value covered = none;
    for (auto row :
         catalog.getTransitions().getAsRange<upf::StateTransitionAttr>()) {
      Value occurred = flag(false);
      for (auto pair : endpoints(row)) {
        if (!row.getIllegal() && !catalog.getComplete())
          continue;
        if (!row.getIllegal() && legalPairs.contains(pair))
          continue;
        APInt allowed = intermediates(pair);
        Value occurrence = directlyOccurs(pair, allowed);
        auto &source = progress[pair.first];
        if (!row.getIllegal()) {
          if (!allowed.isZero()) {
            auto path = follow(pair, allowed, occurrence);
            source.pending = either(source.pending, path.pending);
            source.continuing = either(source.continuing, path.continuation);
            covered = either(covered, path.continuation);
            paths.push_back(path);
          }
          legalPairs.insert(pair);
        }
        source.finished = either(source.finished, occurrence);
        occurred = either(occurred, occurrence);
      }
      if (row.getIllegal())
        report(occurred,
               (Twine("illegal power state transition ") +
                row.getName().getValue()).str(),
               "6.7/9.4");
      covered = either(covered, occurred);
    }
    for (auto path : paths) {
      // IEEE 1801-2018 4.7.10 (upf.txt:3064-3067): when a transition
      // completes, ignore other still-pending paths with the same start.
      Value unfinished = negate(progress[path.source].finished);
      Value keep = both(path.continuation, unfinished);
      store(builder, location, path.cell, keep);
    }

    if (catalog.getComplete()) {
      // IEEE 1801-2018 6.7 (upf.txt:5557) closes the transition catalog.
      // Follow informative Annex H.3.2 (31796-31797): every actual edge
      // outside the declared catalog and its admissible paths is illegal.
      Value abandoned = none;
      for (auto source : progress) {
        // An unrelated current state can end every path from the original
        // source. A legal edge beginning at the last intermediate state
        // cannot retroactively authorize the abandoned sequence.
        Value accepted = either(source.continuing, source.finished);
        Value rejected = negate(accepted);
        Value ended = both(source.pending, rejected);
        abandoned = either(abandoned, ended);
      }
      Value unlisted = negate(covered);
      Value outside = either(unlisted, abandoned);
      Value illegal = both(changed, outside);
      report(illegal,
             "illegal power state transition outside the complete catalog",
             "4.7.10/6.7");
    }
  }
};
} // namespace

void monitorPowerStateTransitions(
    OpBuilder &builder, upf::UPFStateTransitionsOp catalog, Value context,
    ArrayRef<PowerStateActivity> states, bool allowUndefined,
    llvm::function_ref<Descriptor(Location, StringRef, Type)> storage,
    llvm::function_ref<void(Value, StringRef, StringRef)> report) {
  TransitionMonitor(builder, catalog, context, states, allowUndefined, storage,
                    report)
      .run();
}
} // namespace talos::upf_detail
