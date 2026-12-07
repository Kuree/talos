#include "PowerState.h"
#include "mlir/Dialect/Arith/IR/Arith.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SetVector.h"
using namespace mlir;
namespace talos {
llvm::SmallVector<upf::UPFSupplySetOp>
getRetentionSupplyPolicies(Operation *from, FlatSymbolRefAttr root,
                           SymbolTableCollection *symbols,
                           llvm::function_ref<bool()> charge) {
  SmallVector<upf::UPFSupplySetOp> result;
  auto lookup = [&](Operation *from, FlatSymbolRefAttr ref) {
    return symbols ? symbols->lookupNearestSymbolFrom<upf::UPFSupplySetOp>(from,
                                                                           ref)
                   : SymbolTable::lookupNearestSymbolFrom<upf::UPFSupplySetOp>(
                         from, ref);
  };
  llvm::DenseSet<Operation *> seen, included;
  SmallVector<std::pair<upf::UPFSupplySetOp, bool>> pending{
      {lookup(from, root), true}};
  while (!pending.empty()) {
    if (charge && !charge())
      return {};
    auto [set, supplier] = pending.pop_back_val();
    if (!set)
      continue;
    if ((supplier || (!set.getOwnerAttr() && !set.getStrategyAttr())) &&
        included.insert(set).second)
      result.push_back(set);
    if (!seen.insert(set).second)
      continue;
    if (auto associated = set.getAssociatedAttr())
      for (auto attr : llvm::reverse(associated))
        pending.emplace_back(lookup(set, cast<FlatSymbolRefAttr>(attr)), false);
    if (auto source = set.getBindingAttr())
      pending.emplace_back(lookup(set, source), true);
  }
  return result;
}
namespace {
Value integer(OpBuilder &b, Location loc, int64_t value, unsigned width) {
  return arith::ConstantIntOp::create(b, loc, value, width);
}
Value predicate(upf::SupplyExpressionAttr expression, OpBuilder &b,
                Location loc, llvm::function_ref<Value(FlatSymbolRefAttr)> read,
                std::optional<upf::PartialOnTranslation> translation) {
  using O = upf::SupplyExpressionOpcode;
  SmallVector<Value> stack;
  for (auto attr : expression.getTokens()) {
    auto token = cast<upf::SupplyExpressionTokenAttr>(attr);
    O code = token.getOpcode();
    if (code == O::State || code == O::Voltage) {
      Value value = read(token.getSupply());
      if (code == O::State) {
        stack.push_back(interpretedSupplyState(b, loc, value, translation));
      } else {
        // 4.7.2/6.5.4: compare real volts, not a rounded write request.
        // Decode signed32 first (also on wasm32), then divide by exact 1e6.
        // Aggregate equality and explicit .voltage use this identical path.
        value = arith::ShRUIOp::create(b, loc, value, integer(b, loc, 2, 64));
        value = arith::TruncIOp::create(b, loc, b.getI32Type(), value);
        value = sim::SimRealFromIntegerOp::create(b, loc, b.getF64Type(), value,
                                                  true);
        Value scale = arith::ConstantOp::create(b, loc, b.getF64FloatAttr(1e6));
        stack.push_back(arith::DivFOp::create(b, loc, value, scale));
      }
      continue;
    }
    if (code == O::Real) {
      stack.push_back(arith::ConstantOp::create(b, loc, token.getReal()));
      continue;
    }
    if (code == O::StateValue || code == O::Boolean) {
      stack.push_back(arith::ConstantOp::create(b, loc, token.getValue()));
      continue;
    }
    Value right = stack.pop_back_val();
    if (code == O::Not || code == O::BitNot) {
      stack.push_back(
          arith::XOrIOp::create(b, loc, right, integer(b, loc, 1, 1)));
      continue;
    }
    Value left = stack.pop_back_val(), result;
    if (code == O::And || code == O::BitAnd)
      result = arith::AndIOp::create(b, loc, left, right);
    else if (code == O::Or || code == O::BitOr)
      result = arith::OrIOp::create(b, loc, left, right);
    else if (code == O::BitXor)
      result = arith::XOrIOp::create(b, loc, left, right);
    else if (left.getType().isF64()) {
      arith::CmpFPredicate p;
      switch (code) {
      case O::Equal:
        p = arith::CmpFPredicate::OEQ;
        break;
      case O::NotEqual:
        p = arith::CmpFPredicate::ONE;
        break;
      case O::Less:
        p = arith::CmpFPredicate::OLT;
        break;
      case O::LessEqual:
        p = arith::CmpFPredicate::OLE;
        break;
      case O::Greater:
        p = arith::CmpFPredicate::OGT;
        break;
      case O::GreaterEqual:
        p = arith::CmpFPredicate::OGE;
        break;
      default:
        llvm_unreachable("verified supply float comparison");
      }
      result = arith::CmpFOp::create(b, loc, p, left, right);
    } else
      result =
          arith::CmpIOp::create(b, loc,
                                code == O::Equal ? arith::CmpIPredicate::eq
                                                 : arith::CmpIPredicate::ne,
                                left, right);
    stack.push_back(result);
  }
  return stack.back();
}
} // namespace
Value interpretedSupplyState(
    OpBuilder &b, Location loc, Value packed,
    std::optional<upf::PartialOnTranslation> translation) {
  // IEEE 1801-2018 6.47: translate observed state for policy evaluation only.
  // Predicate literals, voltage bits, and the underlying supply stay unchanged.
  Value state = arith::AndIOp::create(b, loc, packed, integer(b, loc, 3, 64));
  state = arith::TruncIOp::create(b, loc, b.getI32Type(), state);
  if (translation) {
    Value partial = arith::CmpIOp::create(b, loc, arith::CmpIPredicate::eq,
                                          state, integer(b, loc, 2, 32));
    Value replacement =
        integer(b, loc, *translation == upf::PartialOnTranslation::FullOn, 32);
    state = arith::SelectOp::create(b, loc, partial, replacement, state);
  }
  return state;
}
SmallVector<FlatSymbolRefAttr> getSupplySetReferences(upf::UPFSupplySetOp set) {
  llvm::SetVector<Attribute> refs;
  bool defaultOn = true;
  if (auto states = set.getStatesAttr())
    for (auto attr : states) {
      auto state = cast<upf::PowerStateAttr>(attr);
      if (state.getName().getValue() == "ON" &&
          (state.getCondition() || state.getLogicCondition()))
        defaultOn = false;
      if (auto condition = state.getCondition())
        for (auto attr : condition.getTokens())
          if (auto supply =
                  cast<upf::SupplyExpressionTokenAttr>(attr).getSupply())
            refs.insert(supply);
    }
  if (defaultOn)
    for (auto function : set.getRequired())
      refs.insert(cast<FlatSymbolRefAttr>(
          set.getFunctions().get(cast<StringAttr>(function).getValue())));
  SmallVector<FlatSymbolRefAttr> result;
  for (auto ref : refs)
    result.push_back(cast<FlatSymbolRefAttr>(ref));
  return result;
}
SmallVector<upf::ExpressionTokenAttr>
getSupplySetControlReferences(upf::UPFSupplySetOp set) {
  llvm::SetVector<upf::ExpressionTokenAttr> controls;
  if (auto states = set.getStatesAttr())
    for (auto state : states.getAsRange<upf::PowerStateAttr>())
      if (auto expression = state.getLogicCondition())
        for (auto token :
             expression.getTokens().getAsRange<upf::ExpressionTokenAttr>())
          if (token.getOpcode() == upf::ExpressionOpcode::Control)
            controls.insert(token);
  return SmallVector<upf::ExpressionTokenAttr>(controls.begin(),
                                               controls.end());
}
unsigned getSupplyStateSelectionID(upf::UPFSupplySetOp set, StringRef name) {
  constexpr unsigned selectedOn = 1, selectedOff = 2, firstNamed = 3;
  if (name == "ON")
    return selectedOn;
  if (name == "OFF")
    return selectedOff;
  if (auto states = set.getStatesAttr())
    for (auto [index, row] :
         llvm::enumerate(states.getAsRange<upf::PowerStateAttr>()))
      if (row.getName().getValue() == name)
        return firstNamed + index;
  return 0;
}
SupplyStateEvaluation
evaluateSupplySet(upf::UPFSupplySetOp set, OpBuilder &b, Location loc,
                  Value context,
                  const llvm::StringMap<upf_detail::Descriptor> &descriptors,
                  llvm::function_ref<Value(FlatSymbolRefAttr)> read,
                  ActiveSupplyStates *activeStates, Value selection) {
  auto translation = upf::getPartialOnTranslation(set);
  auto bit = [&](bool value) { return integer(b, loc, value, 1); };
  auto negate = [&](Value value) -> Value {
    return arith::XOrIOp::create(b, loc, value, bit(true));
  };
  auto explicitlyActive = [&](StringRef name) -> Value {
    auto id = getSupplyStateSelectionID(set, name);
    Value value = integer(b, loc, id, 32);
    return arith::CmpIOp::create(b, loc, arith::CmpIPredicate::eq, selection,
                                 value);
  };
  Value supplyMismatch;
  auto condition = [&](upf::PowerStateAttr state) -> Value {
    Value supply;
    if (state && state.getCondition())
      supply = predicate(state.getCondition(), b, loc, read, translation);
    if (!state || !state.getLogicCondition()) {
      if (supply)
        return supply;
      // IEEE 1801-2018 9.3.2 (upf.txt:14368-14374): a deferred state
      // without a supply expression can be made active by set_power_state.
      if (state && selection)
        return explicitlyActive(state.getName().getValue());
      return bit(false);
    }
    Value active = upf_detail::Expression(state.getLogicCondition())
                       .predicate(b, loc, context, descriptors);
    // IEEE 1801-2018 9.3.2 (upf.txt:14368-14374): the defining logic
    // expression activates the state. Its supply expression is checked
    // separately while that state is active.
    if (supply) {
      Value mismatch = arith::AndIOp::create(b, loc, active, negate(supply));
      supplyMismatch =
          supplyMismatch
              ? arith::OrIOp::create(b, loc, supplyMismatch, mismatch)
              : mismatch;
    }
    return active;
  };
  upf::PowerStateAttr onState, offState;
  if (auto states = set.getStatesAttr())
    for (auto attr : states) {
      auto state = cast<upf::PowerStateAttr>(attr);
      if (state.getName().getValue() == "ON")
        onState = state;
      if (state.getName().getValue() == "OFF")
        offState = state;
    }
  Value on;
  if (onState && (onState.getCondition() || onState.getLogicCondition()))
    on = condition(onState);
  else {
    // 4.7.4: infer FULL_ON only for an unmodified ON definition.
    on = bit(true);
    for (auto function : set.getRequired()) {
      auto root = cast<FlatSymbolRefAttr>(
          set.getFunctions().get(cast<StringAttr>(function).getValue()));
      Value state = interpretedSupplyState(b, loc, read(root), translation);
      Value full = arith::CmpIOp::create(b, loc, arith::CmpIPredicate::eq,
                                         state, integer(b, loc, 1, 32));
      on = arith::AndIOp::create(b, loc, on, full);
    }
    // IEEE 1801-2018 4.7.4 (upf.txt:2801-2804): predefined ON can be
    // active either from the all-functions policy or explicit selection.
    if (selection) {
      Value requested = explicitlyActive("ON");
      on = arith::OrIOp::create(b, loc, on, requested);
    }
  }
  Value seen = bit(false), normal = bit(false), conflict = bit(false),
        illegal = bit(false);
  auto add = [&](Value active, bool isNormal, bool isIllegal) {
    conflict = arith::OrIOp::create(
        b, loc, conflict, arith::AndIOp::create(b, loc, seen, active));
    seen = arith::OrIOp::create(b, loc, seen, active);
    if (isNormal)
      normal = arith::OrIOp::create(b, loc, normal, active);
    if (isIllegal)
      illegal = arith::OrIOp::create(b, loc, illegal, active);
  };
  add(on, true, onState && onState.getIllegal());
  if (activeStates)
    activeStates->emplace_back("ON", on);
  if (auto states = set.getStatesAttr())
    for (auto attr : states) {
      auto state = cast<upf::PowerStateAttr>(attr);
      auto name = state.getName().getValue();
      if (name == "ON" || name == "OFF")
        continue;
      Value active = condition(state);
      add(active, state.getSimstate() == upf::Simstate::Normal,
          state.getIllegal());
      if (activeStates)
        activeStates->emplace_back(name, active);
    }
  // 9.3.2/6.5.6(m): explicit OFF does not remove the fallback. Gaps are
  // still OFF, including under -complete. Illegal rows retain their simstate.
  Value describedOff = condition(offState);
  if (!offState && selection)
    describedOff = explicitlyActive("OFF");
  Value fallback = negate(seen);
  Value off = arith::OrIOp::create(b, loc, describedOff, fallback);
  add(off, false, offState && offState.getIllegal());
  if (activeStates) {
    activeStates->emplace_back("OFF", off);
    activeStates->emplace_back("ERROR", conflict);
    activeStates->emplace_back("UNDEFINED", negate(seen));
  }
  // 4.7.3: flat fundamental rows are exclusive; corruption precedence
  // between independent sets must not hide an overlap within one set.
  normal = arith::AndIOp::create(b, loc, normal, negate(conflict));
  return {normal, conflict, illegal, supplyMismatch};
}
} // namespace talos
