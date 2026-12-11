#include "PowerStateControls.h"
#include "PowerState.h"
#include "SupplyNetwork.h"
#include "talos/Dialect/Simulation/SimulationDesignOps.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/MapVector.h"

namespace talos::upf_detail {
namespace {
constexpr int32_t off = 0;
constexpr int32_t fullOn = 1;
constexpr int32_t undetermined = 3;

void addSupplyWrite(PowerStateCommandPlan &plan,
                    llvm::MapVector<FlatSymbolRefAttr, int32_t> &assignments,
                    FlatSymbolRefAttr root, int32_t state) {
  auto [previous, inserted] = assignments.try_emplace(root, state);
  if (!inserted && previous->second != state)
    plan.error = "power state assigns different values to the same supply root";
}

void planExpression(PowerStateCommandPlan &plan,
                    llvm::MapVector<FlatSymbolRefAttr, int32_t> &assignments,
                    upf::SupplyExpressionAttr expression) {
  using Opcode = upf::SupplyExpressionOpcode;
  struct Term {
    upf::SupplyExpressionTokenAttr token;
    unsigned left = 0, right = 0;
  };
  auto isUnary = [](Opcode opcode) {
    return opcode == Opcode::Not || opcode == Opcode::BitNot;
  };
  auto isOperand = [](Opcode opcode) {
    return opcode == Opcode::State || opcode == Opcode::Voltage ||
           opcode == Opcode::StateValue || opcode == Opcode::Real ||
           opcode == Opcode::Boolean;
  };
  SmallVector<Term> terms;
  SmallVector<unsigned> stack;
  for (auto token :
       expression.getTokens().getAsRange<upf::SupplyExpressionTokenAttr>()) {
    Term term{token};
    auto opcode = token.getOpcode();
    if (!isOperand(opcode))
      term.right = stack.pop_back_val();
    if (!isOperand(opcode) && !isUnary(opcode))
      term.left = stack.pop_back_val();
    stack.push_back(terms.size());
    terms.push_back(term);
  }
  SmallVector<std::pair<unsigned, bool>> pending{{stack.back(), false}};
  while (!pending.empty()) {
    auto [index, negated] = pending.pop_back_val();
    auto &term = terms[index];
    auto opcode = term.token.getOpcode();
    if (isUnary(opcode)) {
      pending.emplace_back(term.right, !negated);
      continue;
    }
    if (opcode == Opcode::And || opcode == Opcode::Or ||
        opcode == Opcode::BitAnd || opcode == Opcode::BitOr) {
      bool disjunction = opcode == Opcode::Or || opcode == Opcode::BitOr;
      // IEEE 1801-2018 4.7.3 and 9.3.1 (upf.txt:2684-2702,14286-14287):
      // a disjunction is indefinite, including a negated conjunction.
      if (disjunction != negated) {
        plan.error = "cannot activate an indefinite power state";
        return;
      }
      pending.emplace_back(term.right, negated);
      pending.emplace_back(term.left, negated);
      continue;
    }
    if (opcode == Opcode::BitXor) {
      plan.error = "cannot activate an indefinite power state";
      return;
    }
    if ((opcode == Opcode::Equal || opcode == Opcode::NotEqual) &&
        (!isOperand(terms[term.left].token.getOpcode()) ||
         !isOperand(terms[term.right].token.getOpcode()))) {
      plan.error =
          "supply predicate requires unsupported Boolean state control";
      return;
    }
    if (opcode != Opcode::Equal && opcode != Opcode::NotEqual)
      continue;
    auto left = terms[term.left].token;
    auto right = terms[term.right].token;
    if (right.getOpcode() == Opcode::State)
      std::swap(left, right);
    if (left.getOpcode() != Opcode::State || !left.getFunction() ||
        right.getOpcode() != Opcode::StateValue)
      continue;
    // IEEE 1801-2018 9.3.1 (upf.txt:14258-14263): equality writes the
    // state field and inequality writes UNDETERMINED. Account for the
    // parser lowering aggregate comparisons to equality plus negation.
    bool unequal = negated != (opcode == Opcode::NotEqual);
    auto state = unequal ? undetermined : right.getValue().getInt();
    addSupplyWrite(plan, assignments, left.getSupply(), state);
  }
}

PowerStateCommandPlan planState(upf::UPFSupplySetOp set,
                                upf::PowerStateAttr row, StringAttr name,
                                const llvm::StringMap<Descriptor> &supplies,
                                SymbolTableCollection &symbols) {
  PowerStateCommandPlan plan{
      name, getSupplyStateSelectionID(set, name.getValue()), {}, {}, {}};
  // IEEE 1801-2018 4.7.3 and 9.3.1 (upf.txt:2684-2702,14286-14287):
  // a disjunction of control terms is indefinite and cannot be requested.
  if (row && row.getLogicCondition() &&
      llvm::any_of(row.getLogicCondition()
                       .getTokens()
                       .getAsRange<upf::ExpressionTokenAttr>(),
                   [](auto token) {
                     auto opcode = token.getOpcode();
                     return opcode == upf::ExpressionOpcode::Or ||
                            opcode == upf::ExpressionOpcode::BitOr ||
                            opcode == upf::ExpressionOpcode::BitXor;
                   })) {
    plan.error = "cannot activate an indefinite power state";
    return plan;
  }
  llvm::MapVector<FlatSymbolRefAttr, int32_t> assignments;
  if (row && row.getCondition()) {
    planExpression(plan, assignments, row.getCondition());
  } else {
    auto simstate = row                        ? row.getSimstate()
                    : name.getValue() == "OFF" ? upf::Simstate::Corrupt
                                               : upf::Simstate::Normal;
    if (simstate == upf::Simstate::Unspecified) {
      plan.error = "deferred power state has no supported simstate";
      return plan;
    }
    // IEEE 1801-2018 9.3.1 (upf.txt:14264-14268): absent a supply
    // expression, drive each actual supply function according to its simstate.
    int32_t state = simstate == upf::Simstate::Corrupt ? off : fullOn;
    for (auto function : set.getPopulatedFunctions().getAsRange<StringAttr>()) {
      auto root = cast<FlatSymbolRefAttr>(set.getFunctions().get(function));
      addSupplyWrite(plan, assignments, root, state);
    }
  }
  if (!plan.error.empty())
    return plan;
  for (auto [symbol, state] : assignments) {
    auto root = symbols.lookupNearestSymbolFrom<upf::UPFSupplyOp>(set, symbol);
    if (!root || !root.getWritable()) {
      plan.error = "power state requires changing a protected supply";
      return plan;
    }
    auto cell = supplies.find(symbol.getValue());
    if (cell == supplies.end()) {
      plan.error = "power state requires a missing supply";
      return plan;
    }
    plan.supplies.push_back({cell->second, state});
  }
  return plan;
}
using State = std::pair<Operation *, StringAttr>;

struct StateCatalog {
  SmallVector<StringAttr> names;
  DenseMap<StringAttr, unsigned> byName;
  DenseMap<StringAttr, StringAttr> parents;
  DenseMap<StringAttr, upf::GroupStateAttr> rows;
  DenseMap<StringAttr, PowerStateCommandPlan> leaves;

  void add(StringAttr name) {
    byName.try_emplace(name, names.size());
    names.push_back(name);
  }

  bool refines(StringAttr state, StringAttr abstract) const {
    unsigned remaining = parents.size();
    for (auto parent = parents.lookup(state); parent && remaining--;
         parent = parents.lookup(parent))
      if (parent == abstract)
        return true;
    return false;
  }
};

FailureOr<SmallVector<upf::StateReferenceAttr>>
requestedStates(upf::StateLogicAttr condition) {
  Expression expression(condition);
  SmallVector<upf::StateReferenceAttr> result;
  using Opcode = upf::ExpressionOpcode;
  // A definite defining expression contains positive state terms at the
  // top level of a conjunction. HDL terms can be evaluated separately
  // and are never driven by set_power_state (upf.txt:2684-2702,14282-14292).
  SmallVector<unsigned> terms{unsigned(expression.nodes.size() - 1)};
  llvm::SmallDenseSet<unsigned, 8> topLevelReferences;
  while (!terms.empty()) {
    auto index = terms.pop_back_val();
    const auto &node = expression.nodes[index];
    if (node.state) {
      topLevelReferences.insert(index);
      result.push_back(node.state);
      continue;
    }
    auto opcode = node.token.getOpcode();
    if (opcode == Opcode::And || opcode == Opcode::BitAnd) {
      terms.push_back(node.right);
      terms.push_back(node.left);
    }
  }
  for (auto [index, node] : llvm::enumerate(expression.nodes)) {
    if (node.state) {
      if (!topLevelReferences.contains(index))
        return failure();
      continue;
    }
    auto opcode = node.token.getOpcode();
    if (opcode == Opcode::Or || opcode == Opcode::BitOr ||
        opcode == Opcode::BitXor)
      return failure();
  }
  return result;
}

struct ActivationPlanner {
  const PowerStateControls &controls;
  const DenseMap<Operation *, StateCatalog> &catalogs;
  SymbolTableCollection &symbols;

  PowerStateCommandPlan build(Operation *object, StringAttr name) {
    PowerStateCommandPlan plan{name, 0, {}, {}, {}};
    SmallVector<State> pending{{object, name}};
    llvm::MapVector<Operation *, StringAttr> selected;
    llvm::MapVector<uint64_t, PowerStateSupplyWrite> supplies;
    llvm::DenseSet<State> visited;
    // 9.3.1 (upf.txt:14272-14294) explicitly describes recursion for
    // domains, composite domains and groups. The function's error list
    // (21403-21409) confirms the broader object kinds. The narrower prose
    // list (21389-21391) does not describe these simulation semantics.
    while (!pending.empty()) {
      auto state = pending.pop_back_val();
      if (!visited.insert(state).second)
        continue;
      auto [target, stateName] = state;
      auto catalog = catalogs.find(target);
      if (catalog == catalogs.end() ||
          !catalog->second.byName.count(stateName)) {
        plan.error =
            "power-state definition refers to an unknown object or state";
        return plan;
      }
      const auto &definitions = catalog->second;
      auto [prior, inserted] = selected.try_emplace(target, stateName);
      if (!inserted && prior->second != stateName) {
        if (definitions.refines(stateName, prior->second))
          prior->second = stateName;
        else if (!definitions.refines(prior->second, stateName)) {
          plan.error =
              "activation requests unrelated states of one power object";
          return plan;
        }
      }
      if (auto leaf = definitions.leaves.find(stateName);
          leaf != definitions.leaves.end()) {
        if (!leaf->second.error.empty()) {
          plan.error = leaf->second.error;
          return plan;
        }
        for (const auto &write : leaf->second.supplies) {
          auto [previous, added] = supplies.try_emplace(write.storage.id, write);
          if (!added && previous->second.state != write.state) {
            plan.error =
                "power state assigns different values to the same supply root";
            return plan;
          }
        }
        continue;
      }
      if (auto parent = definitions.parents.lookup(stateName))
        pending.emplace_back(target, parent);
      auto condition = definitions.rows.lookup(stateName).getCondition();
      if (!condition)
        continue;
      auto referenced = requestedStates(condition);
      if (failed(referenced)) {
        plan.error = "cannot activate an indefinite power state";
        return plan;
      }
      for (auto ref : llvm::reverse(*referenced)) {
        auto *owner = symbols.lookupNearestSymbolFrom(target, ref.getObject());
        pending.emplace_back(owner, ref.getState());
      }
    }

    for (const auto &entry : supplies)
      plan.supplies.push_back(entry.second);
    for (auto [target, stateName] : selected) {
      const auto &definitions = catalogs.find(target)->second;
      auto symbol = SymbolTable::getSymbolName(target);
      const auto &control = controls.find(symbol.getValue())->second;
      auto id = [&](StringAttr state) {
        if (auto leaf = definitions.leaves.find(state);
            leaf != definitions.leaves.end())
          return leaf->second.selection;
        return definitions.byName.find(state)->second + 1;
      };
      PowerStateSelectionWrite marker{control.selection, control.time,
                                       id(stateName), {}, {}};
      for (StringAttr other : definitions.names) {
        if (definitions.refines(other, stateName)) {
          marker.related.push_back(id(other));
          marker.refinements.push_back(id(other));
        } else if (definitions.refines(stateName, other)) {
          marker.related.push_back(id(other));
        }
      }
      plan.markers.push_back(std::move(marker));
    }
    return plan;
  }
};
} // namespace

PowerStateControls planPowerStateControls(
    ModuleOp module, ArrayRef<upf::UPFSupplySetOp> sets,
    ArrayRef<upf::UPFStateGroupOp> groups,
    const llvm::StringMap<Descriptor> &supplies,
    llvm::function_ref<Descriptor(Location, StringRef, Type)> createStorage) {
  PowerStateControls controls;
  bool used = false;
  module.walk([&](upf::UPFSetPowerStateOp) { used = true; });
  if (!used)
    return controls;
  SymbolTableCollection symbols;
  DenseMap<Operation *, StateCatalog> catalogs;
  auto allocate = [&](Operation *object, StringAttr name) -> StateCatalog & {
    Location loc = object->getLoc();
    std::string prefix = (Twine("__upf_selection.") + name.getValue()).str();
    auto selection = createStorage(loc, prefix,
                                   IntegerType::get(module.getContext(), 32));
    auto time = createStorage(loc, prefix + ".time",
                              IntegerType::get(module.getContext(), 64));
    controls.try_emplace(name.getValue(),
                         PowerStateControl{name, selection, time, {}, {}});
    return catalogs[object];
  };

  for (auto set : sets) {
    auto &catalog = allocate(set, set.getSymNameAttr());
    upf::PowerStateAttr on, off;
    if (auto states = set.getStatesAttr())
      for (auto row : states.getAsRange<upf::PowerStateAttr>()) {
        StringAttr name = row.getName();
        if (name.getValue() == "ON")
          on = row;
        else if (name.getValue() == "OFF")
          off = row;
        else {
          catalog.add(name);
          if (auto parent = row.getAbstractState())
            catalog.parents.try_emplace(name, parent);
          auto plan = planState(set, row, name, supplies, symbols);
          catalog.leaves.try_emplace(name, std::move(plan));
        }
      }
    for (auto [spelling, row] :
         {std::pair<StringRef, upf::PowerStateAttr>{"ON", on}, {"OFF", off}}) {
      auto name = StringAttr::get(module.getContext(), spelling);
      catalog.add(name);
      auto plan = planState(set, row, name, supplies, symbols);
      catalog.leaves.try_emplace(name, std::move(plan));
    }
  }
  for (auto group : groups) {
    auto &catalog = allocate(group, group.getSymNameAttr());
    for (auto row : group.getStates().getAsRange<upf::GroupStateAttr>()) {
      auto name = row.getName();
      catalog.add(name);
      if (auto parent = row.getAbstractState())
        catalog.parents.try_emplace(name, parent);
      catalog.rows.try_emplace(name, row);
    }
  }
  ActivationPlanner planner{controls, catalogs, symbols};
  for (const auto &[object, catalog] : catalogs) {
    auto symbol = SymbolTable::getSymbolName(object);
    auto &control = controls.find(symbol.getValue())->second;
    for (StringAttr name : catalog.names)
      control.states.push_back(planner.build(object, name));
  }

  // Models and instances are recognized through the existing simulation
  // scope inventory (upf.txt:21403-21409). An already installed UPF
  // catalog retains precedence if it has the same string name.
  auto unsupported = [&](StringAttr name, StringRef explanation) {
    controls.try_emplace(name.getValue(),
                         PowerStateControl{name, {}, {}, {}, explanation});
  };
  sim::forEachDesignOp(module, [&](sim::SimScopeDeclOp scope) {
    auto definition = scope.getDefinitionNameAttr();
    auto path = scope.getHierarchicalNameAttr();
    if (!definition || !path)
      return;
    unsupported(definition, "power states on HDL models are not supported");
    auto instance = StringAttr::get(module.getContext(),
                                     absoluteSupplyHandle(path.getValue()));
    unsupported(instance, "power states on HDL instances are not supported");
  });
  return controls;
}
} // namespace talos::upf_detail
