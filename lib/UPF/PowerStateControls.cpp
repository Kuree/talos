#include "PowerStateControls.h"
#include "PowerState.h"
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
      name, getSupplyStateSelectionID(set, name.getValue()), {}, {}};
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
    plan.supplies.push_back({cell->second.id, state});
  }
  return plan;
}
} // namespace

PowerStateControls planPowerStateControls(
    ModuleOp module, ArrayRef<upf::UPFSupplySetOp> sets,
    const llvm::StringMap<Descriptor> &supplies,
    llvm::function_ref<Descriptor(Location, StringRef, Type)> createStorage) {
  PowerStateControls controls;
  bool used = false;
  module.walk([&](upf::UPFSetPowerStateOp) { used = true; });
  if (!used)
    return controls;
  SymbolTableCollection symbols;
  for (auto set : sets) {
    StringRef name = set.getSymName();
    auto idType = IntegerType::get(module.getContext(), 32);
    auto timeType = IntegerType::get(module.getContext(), 64);
    std::string prefix = (Twine("__upf_selection.") + name).str();
    auto selection = createStorage(set.getLoc(), prefix, idType);
    auto time = createStorage(set.getLoc(), prefix + ".time", timeType);
    auto &control =
        controls
            .try_emplace(
                name,
                PowerStateControl{set.getSymNameAttr(), selection, time, {}})
            .first->second;
    upf::PowerStateAttr on, off;
    if (auto states = set.getStatesAttr()) {
      for (auto row : states.getAsRange<upf::PowerStateAttr>()) {
        StringRef state = row.getName().getValue();
        if (state == "ON")
          on = row;
        else if (state == "OFF")
          off = row;
        else
          control.states.push_back(
              planState(set, row, row.getName(), supplies, symbols));
      }
    }
    control.states.push_back(
        planState(set, on, StringAttr::get(module.getContext(), "ON"), supplies,
                  symbols));
    control.states.push_back(
        planState(set, off, StringAttr::get(module.getContext(), "OFF"),
                  supplies, symbols));
  }
  return controls;
}
} // namespace talos::upf_detail
