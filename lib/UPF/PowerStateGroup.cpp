#include "PowerStateGroup.h"
#include "PowerState.h"
#include "StateTransitions.h"
#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/SymbolTable.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/SmallVector.h"
#include <set>
#include <tuple>
#include <vector>

namespace talos::upf_detail {
namespace {
constexpr StringLiteral undefinedState = "UNDEFINED";
constexpr StringLiteral errorState = "ERROR";

struct StateNode {
  upf::UPFStateGroupOp group;
  // A null row denotes one of the two predefined states of the group.
  upf::GroupStateAttr row;
  StringAttr name;
  Expression condition;
  SmallVector<unsigned> dependencies;
  std::optional<unsigned> abstractState;
  unsigned selection = 0;
  DenseMap<upf::StateReferenceAttr, unsigned> groupReferences;
  DenseMap<upf::StateReferenceAttr, upf::UPFSupplySetOp> supplyReferences;

  StateNode(upf::UPFStateGroupOp group, StringAttr name,
            upf::GroupStateAttr row)
      : group(group), row(row), name(name),
        condition(row ? row.getCondition() : upf::StateLogicAttr{}) {}
};

struct StateGroupPlan {
  const PowerStateGroupLowering &lowering;
  std::vector<StateNode> nodes;
  DenseMap<std::pair<Operation *, StringAttr>, unsigned> stateIndices;
  DenseMap<Operation *, SmallVector<unsigned>> groupRows;
  SmallVector<unsigned> rank;

  explicit StateGroupPlan(const PowerStateGroupLowering &lowering)
      : lowering(lowering) {}

  void add(upf::UPFStateGroupOp group, StringAttr name,
           upf::GroupStateAttr row) {
    stateIndices.try_emplace({group, name}, nodes.size());
    if (row)
      groupRows[group].push_back(nodes.size());
    nodes.emplace_back(group, name, row);
    if (row)
      nodes.back().selection = groupRows[group].size();
  }

  LogicalResult collect(ArrayRef<upf::UPFStateGroupOp> groups) {
    SymbolTableCollection symbols;
    // The module verifier has checked domain owners; physical domains
    // have already been lowered and erased by this point.
    for (auto group : groups) {
      for (auto row : group.getStates().getAsRange<upf::GroupStateAttr>())
        add(group, row.getName(), row);
      for (StringRef name : {StringRef(undefinedState), StringRef(errorState)})
        add(group, StringAttr::get(group.getContext(), name), {});
    }
    for (auto &node : nodes) {
      if (!node.row) {
        node.dependencies = groupRows[node.group];
        continue;
      }
      if (auto parent = node.row.getAbstractState()) {
        node.abstractState = stateIndices.lookup({node.group, parent});
        node.dependencies.push_back(*node.abstractState);
      }
      for (auto token : node.condition.references) {
        auto path = token.getControl().getValue();
        auto found = lowering.descriptors.find(path);
        if (found == lowering.descriptors.end() ||
            sim::getPackedWidth(found->second.type) != token.getSourceWidth())
          return node.group.emitOpError("power-state control is absent or has "
                                        "an incompatible width: ")
                 << path;
      }
      for (auto reference : node.condition.stateReferences) {
        auto target =
            symbols.lookupNearestSymbolFrom(node.group, reference.getObject());
        if (auto set = dyn_cast<upf::UPFSupplySetOp>(target)) {
          node.supplyReferences.try_emplace(reference, set);
          continue;
        }
        auto input = stateIndices.find({target, reference.getState()});
        if (input == stateIndices.end())
          return node.group.emitOpError("references an unknown power state ")
                 << reference.getState() << " of " << reference.getObject();
        node.dependencies.push_back(input->second);
        node.groupReferences.try_emplace(reference, input->second);
      }
    }
    return order();
  }

  LogicalResult order() {
    // IEEE 1801-2018 6.5.6(q) (upf.txt:5410-5411): reject direct or
    // indirect self references. Track individual state identities so distinct
    // rows in two groups can refer to each other without a false group cycle.
    enum class Visit { Unseen, Visiting, Done };
    SmallVector<Visit> visits(nodes.size(), Visit::Unseen);
    rank.resize(nodes.size());
    unsigned nextRank = 0;
    for (unsigned index = 0; index < nodes.size(); ++index) {
      if (visits[index] != Visit::Unseen)
        continue;
      SmallVector<std::pair<unsigned, unsigned>> pending{{index, 0}};
      visits[index] = Visit::Visiting;
      while (!pending.empty()) {
        auto &[current, next] = pending.back();
        auto &node = nodes[current];
        if (next == node.dependencies.size()) {
          visits[current] = Visit::Done;
          rank[current] = nextRank++;
          pending.pop_back();
          continue;
        }
        auto dependency = node.dependencies[next++];
        if (visits[dependency] == Visit::Done)
          continue;
        if (visits[dependency] == Visit::Visiting)
          return node.group.emitOpError("cyclic power-state definition of ")
                 << node.name;
        visits[dependency] = Visit::Visiting;
        pending.emplace_back(dependency, 0);
      }
    }
    return success();
  }

  bool illegal(unsigned state) {
    const auto &node = nodes[state];
    // IEEE 1801-2018 4.7.3 (upf.txt:2738-2744): a refinement of an
    // illegal state is illegal even when its own row has no -illegal flag.
    if (node.row.getIllegal())
      return true;
    return node.abstractState && illegal(*node.abstractState);
  }

  SmallVector<unsigned> dependencies(upf::UPFStateGroupOp group) {
    auto pending = groupRows[group];
    llvm::SetVector<unsigned> needed;
    while (!pending.empty()) {
      auto next = pending.pop_back_val();
      if (needed.insert(next))
        pending.append(nodes[next].dependencies);
    }
    auto result = needed.takeVector();
    llvm::sort(result, [&](unsigned left, unsigned right) {
      return rank[left] < rank[right];
    });
    return result;
  }
};

struct GroupMonitor {
  StateGroupPlan &plan;
  upf::UPFStateGroupOp group;
  OpBuilder &builder;
  Location location;
  sim::SimFuncOp process;
  Value context;
  upf::UPFStateTransitionsOp transitions;
  DenseMap<unsigned, Value> active;
  DenseMap<Operation *, llvm::StringMap<Value>> supplyStates;
  DenseMap<Operation *, Value> selections;
  std::set<std::tuple<uint64_t, bool, bool>> watchedIDs;
  SmallVector<Value> watched;

  GroupMonitor(StateGroupPlan &plan, upf::UPFStateGroupOp group,
               upf::UPFStateTransitionsOp transitions)
      : plan(plan), group(group), builder(plan.lowering.builder),
        location(group.getLoc()),
        process(plan.lowering.createMonitor(location, group.getSymName())),
        context(process.getBody().front().getArgument(0)),
        transitions(transitions) {}

  Value constant(bool state) {
    return arith::ConstantIntOp::create(builder, location, state, 1);
  }
  Value invert(Value value) {
    Value one = constant(true);
    return arith::XOrIOp::create(builder, location, value, one);
  }
  Value either(Value left, Value right) {
    return arith::OrIOp::create(builder, location, left, right);
  }
  void watch(Descriptor cell) {
    if (watchedIDs.emplace(cell.id, cell.net, cell.driver).second)
      watched.push_back(handle(builder, location, context, cell));
  }

  Value supplyState(upf::UPFSupplySetOp set, StringRef name) {
    auto [entry, inserted] = supplyStates.try_emplace(set);
    if (inserted) {
      for (auto reference : getSupplySetReferences(set))
        for (auto cell : plan.lowering.supplyDependencies(reference))
          watch(cell);
      for (auto token : getSupplySetControlReferences(set))
        watch(plan.lowering.descriptors.lookup(token.getControl().getValue()));
      PowerStateActivities states;
      auto read = [&](FlatSymbolRefAttr reference) {
        return plan.lowering.readSupply(location, context, reference);
      };
      if (auto cell = findPowerStateSelection(plan.lowering.stateControls, set))
        watch(*cell);
      Value selected = readPowerStateSelection(
          builder, location, context, plan.lowering.stateControls, set);
      evaluateSupplySet(set, builder, location, context,
                        plan.lowering.descriptors, read, &states, selected);
      for (auto state : states)
        entry->second.try_emplace(state.name, state.active);
    }
    return entry->second.lookup(name);
  }

  PowerStateActivities activities(upf::UPFStateGroupOp object) {
    PowerStateActivities states;
    for (unsigned state : plan.groupRows[object]) {
      const auto &node = plan.nodes[state];
      auto parent = node.row.getAbstractState();
      states.push_back({node.name.getValue(), active.lookup(state),
                        parent ? parent.getValue() : StringRef{}, {}});
    }
    findCurrentPowerStates(builder, location, states);
    return states;
  }

  std::pair<Value, Value> checkCurrent(ArrayRef<PowerStateActivity> states) {
    Value seen = constant(false), conflict = constant(false);
    for (auto state : states) {
      Value overlap =
          arith::AndIOp::create(builder, location, seen, state.current);
      conflict = either(conflict, overlap);
      seen = either(seen, state.current);
    }
    return {conflict, invert(seen)};
  }

  Value selectedState(const StateNode &node) {
    auto [entry, inserted] = selections.try_emplace(node.group);
    if (inserted) {
      auto &controls = plan.lowering.stateControls;
      if (auto cell = findPowerStateSelection(controls, node.group))
        watch(*cell);
      entry->second = readPowerStateSelection(builder, location, context,
                                              controls, node.group);
    }
    if (!entry->second)
      return constant(false);
    Value observed = entry->second;
    auto selected = [&](unsigned stateID) -> Value {
      Value id = arith::ConstantIntOp::create(builder, location, stateID, 32);
      return arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                                   observed, id);
    };
    Value enabled = selected(node.selection);
    // A request for a refinement also activates its deferred abstraction
    // (upf.txt:2728-2729,14282-14285). The selector retains the most refined
    // related request while each deferred ancestor still sees membership.
    for (unsigned state : plan.groupRows[node.group]) {
      const auto &candidate = plan.nodes[state];
      for (auto parent = candidate.abstractState; parent;
           parent = plan.nodes[*parent].abstractState)
        if (plan.nodes[*parent].selection == node.selection) {
          Value refined = selected(candidate.selection);
          enabled = either(enabled, refined);
          break;
        }
    }
    return enabled;
  }

  Value evaluate(const StateNode &node) {
    if (!node.row) {
      // A group's predefined states have no effect on its members' simstates.
      auto [conflict, undefined] = checkCurrent(activities(node.group));
      return node.name.getValue() == errorState ? conflict : undefined;
    }
    Value parent;
    if (node.abstractState)
      parent = active.lookup(*node.abstractState);
    if (!node.row.getCondition())
      return parent ? parent : selectedState(node);
    for (auto token : node.condition.references)
      watch(plan.lowering.descriptors.lookup(token.getControl().getValue()));
    auto read = [&](upf::StateReferenceAttr reference) -> Value {
      if (auto source = node.supplyReferences.lookup(reference))
        return supplyState(source, reference.getState().getValue());
      return active.lookup(node.groupReferences.lookup(reference));
    };
    Value condition = node.condition.predicate(
        builder, location, context, plan.lowering.descriptors, read);
    return parent ? arith::AndIOp::create(builder, location, parent, condition)
                  : condition;
  }

  void report(Value error, const Twine &message, StringRef clause = "6.21") {
    auto *display = new Block, *next = new Block;
    process.getBody().push_back(display);
    process.getBody().push_back(next);
    cf::CondBranchOp::create(builder, location, error, display, next);
    builder.setInsertionPointToEnd(display);
    sim::SimErrorOp::create(builder, location, context);
    StringRef kind = group.getDomainAttr() ? "domain" : "group";
    auto text = sim::SimBytesConstantOp::create(
        builder, location,
        (Twine("UPF power state ") + kind + " " + group.getSymName() + ": " +
         message + " (IEEE 1801-2018 " + clause + ")")
            .str());
    constexpr uint32_t stderrDescriptor = 0x80000002u;
    Value output =
        arith::ConstantIntOp::create(builder, location, stderrDescriptor, 32);
    sim::SimDisplayOp::create(builder, location, context, output,
                              ValueRange{text}, true, sim::Radix::Decimal,
                              builder.getDenseI32ArrayAttr({0}), StringAttr{},
                              StringAttr{}, IntegerAttr{}, IntegerAttr{});
    cf::BranchOp::create(builder, location, next);
    builder.setInsertionPointToEnd(next);
  }

  void build() {
    auto *loop = new Block;
    process.getBody().push_back(loop);
    builder.setInsertionPointToEnd(&process.getBody().front());
    cf::BranchOp::create(builder, location, loop);
    builder.setInsertionPointToEnd(loop);
    for (unsigned state : plan.dependencies(group)) {
      Value enabled = evaluate(plan.nodes[state]);
      active.try_emplace(state, enabled);
    }
    // IEEE 1801-2018 6.21 (upf.txt:7288-7292) checks a complete group
    // for a legal active state, independently of its overlap diagnostic.
    auto states = activities(group);
    auto [conflict, undefined] = checkCurrent(states);
    Value legal = constant(false);
    for (unsigned state : plan.groupRows[group])
      if (!plan.illegal(state))
        legal = either(legal, active.lookup(state));
    report(conflict, "overlapping power states");
    if (group.getComplete()) {
      if (group.getDomainAttr())
        report(undefined, "no power state is active in the complete domain",
               "9.3.2");
      else
        report(invert(legal),
               "no legal power state is active in the complete group");
    }
    for (unsigned state : plan.groupRows[group])
      if (plan.nodes[state].row.getIllegal())
        report(active.lookup(state), Twine("illegal power state ") +
                                         plan.nodes[state].name.getValue());
    if (transitions) {
      states.push_back({errorState, conflict, {}, conflict});
      states.push_back({undefinedState, undefined, {}, undefined});
      auto diagnostic = [&](Value error, StringRef message, StringRef clause) {
        report(error, message, clause);
      };
      monitorPowerStateTransitions(builder, transitions, context, states,
                                   !group.getComplete(),
                                   plan.lowering.storage, diagnostic);
    }
    if (watched.empty())
      sim::SimReturnOp::create(builder, location, ValueRange{});
    else
      sim::SimSuspendAnyOp::create(
          builder, location, watched,
          builder.getDenseI32ArrayAttr(SmallVector<int32_t>(watched.size(), 0)),
          schedule::ContinuationSiteAttr{}, sim::EventRegionAttr{}, loop);
  }
};
} // namespace

LogicalResult lowerPowerStateGroups(ArrayRef<upf::UPFStateGroupOp> groups,
                                    const PowerStateGroupLowering &lowering,
                                    ArrayRef<upf::UPFStateTransitionsOp> catalogs) {
  if (groups.empty())
    return success();
  StateGroupPlan plan(lowering);
  if (failed(plan.collect(groups)))
    return failure();
  llvm::StringMap<upf::UPFStateTransitionsOp> transitions;
  for (auto catalog : catalogs)
    transitions.try_emplace(catalog.getObject(), catalog);
  for (auto group : groups) {
    auto catalog = transitions.lookup(group.getSymName());
    if (catalog || group.getComplete() || !group.getStates().empty())
      GroupMonitor(plan, group, catalog).build();
  }
  return success();
}
} // namespace talos::upf_detail
