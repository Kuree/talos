// Power guards and corruption writes remain visible to subsequent analyses.
#include "ClockSnapshot.h"
#include "ControlValue.h"
#include "ElaborateSupply.h"
#include "OrdinaryWrites.h"
#include "PortSupply.h"
#include "PowerState.h"
#include "PowerStateControls.h"
#include "PowerStateGroup.h"
#include "CrossingSelection.h"
#include "StateTransitions.h"
#include "PublicationCallback.h"
#include "ReferenceWindow.h"
#include "Replay.h"
#include "Retention.h"
#include "SupplyStorage.h"
#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/SymbolTable.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"
#include "mlir/Interfaces/ViewLikeInterface.h"
#include "mlir/Pass/Pass.h"
#include "talos/Analysis/DPIEffectAnalysis.h"
#include "talos/Analysis/NetConnectivityAnalysis.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/UPF/UPFOps.h"
#include "talos/Frontend/UPF.h"
#include "llvm/ADT/BitVector.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/IR/DerivedTypes.h"
#include <cmath>
#include <limits>
#include <memory>
#include <set>
#include <tuple>
#include <variant>
using namespace mlir;
namespace talos {
namespace {
using namespace upf_detail;
struct PowerCondition {
  struct SwitchInput {
    Descriptor supply;
    const PowerCondition *producer = nullptr;
    SmallVector<Expression> on, partial;
    llvm::SetVector<upf::ExpressionTokenAttr> references;

    explicit SwitchInput(Descriptor supply) : supply(supply) {}
  };
  Location switchLocation;
  SmallVector<Expression> on, partial, errors;
  SmallVector<SwitchInput, 0> switchInputs;
  Expression off;
  llvm::SetVector<StringRef> controls;
  llvm::SetVector<upf::ExpressionTokenAttr> references, onReferences;
  const llvm::StringMap<Descriptor> &descriptors;
  const llvm::StringMap<Descriptor> &supplies;
  const PowerStateControls &stateControls;
  SmallVector<upf::UPFSupplySetOp> policies;
  SmallVector<Descriptor> policyInputs;
  Descriptor power;
  std::optional<Descriptor> input, ground;
  SmallVector<Descriptor> required;
  std::optional<upf::PartialOnTranslation> translation;
  const PowerCondition *inherited = nullptr;
  const PowerCondition *upstream = nullptr;
  PowerCondition(upf::UPFDomainOp domain,
                 const llvm::StringMap<Descriptor> &descriptors,
                 const llvm::StringMap<Descriptor> &supplies,
                 const PowerStateControls &stateControls)
      : switchLocation(domain.getSwitchLocationAttr()
                           ? Location(domain.getSwitchLocationAttr())
                           : domain.getLoc()),
        off(domain.getOffAttr() ? domain.getOffAttr().getCondition()
                                : upf::ExpressionAttr{}),
        descriptors(descriptors), supplies(supplies),
        stateControls(stateControls),
        power(supplies.lookup(domain.getPowerAttr().getValue())),
        translation(upf::getPartialOnTranslation(domain)) {
    if (auto attr = domain.getInputAttr())
      input = supplies.lookup(attr.getValue());
    if (auto attr = domain.getGroundAttr())
      ground = supplies.lookup(attr.getValue());
    if (auto attrs = domain.getPoliciesAttr()) {
      for (auto attr : attrs)
        policies.push_back(
            SymbolTable::lookupNearestSymbolFrom<upf::UPFSupplySetOp>(
                domain, cast<FlatSymbolRefAttr>(attr)));
    } else if (auto primary = domain.getPrimaryAttr())
      policies.push_back(
          SymbolTable::lookupNearestSymbolFrom<upf::UPFSupplySetOp>(domain,
                                                                    primary));
    std::set<std::tuple<uint64_t, bool, bool>> policyIDs;
    auto addPolicyInput = [&](Descriptor descriptor) {
      if (policyIDs.emplace(descriptor.id, descriptor.net, descriptor.driver)
              .second)
        policyInputs.push_back(descriptor);
    };
    for (auto policy : policies) {
      for (auto ref : getSupplySetReferences(policy))
        addPolicyInput(supplies.lookup(ref.getValue()));
      for (auto token : getSupplySetControlReferences(policy))
        addPolicyInput(descriptors.lookup(token.getControl().getValue()));
      if (auto cell = findPowerStateSelection(stateControls, policy))
        addPolicyInput(*cell);
    }
    if (auto primary = domain.getPrimaryAttr()) {
      auto set = SymbolTable::lookupNearestSymbolFrom<upf::UPFSupplySetOp>(
          domain, primary);
      llvm::DenseSet<uint64_t> seen;
      for (auto attr : set.getRequired()) {
        auto name = cast<StringAttr>(attr).getValue();
        if (name != "power" && name != "ground") {
          auto supply = supplies.lookup(
              cast<FlatSymbolRefAttr>(set.getFunctions().get(name)).getValue());
          if (seen.insert(supply.id).second)
            required.push_back(supply);
        }
      }
    }
    auto collect = [&](const Expression &expression, bool onState) {
      for (auto path : expression.controls)
        controls.insert(path);
      for (auto token : expression.references) {
        references.insert(token);
        if (onState)
          onReferences.insert(token);
      }
    };
    llvm::DenseMap<StringAttr, unsigned> portIndices;
    if (auto ports = domain.getSwitchInputsAttr())
      for (auto port : ports) {
        portIndices.try_emplace(port.getName(), switchInputs.size());
        auto supply = cast<FlatSymbolRefAttr>(port.getValue());
        switchInputs.emplace_back(supplies.lookup(supply.getValue()));
      }
    auto addState = [&](Attribute attr, bool partialState) {
      auto state = cast<upf::SwitchStateAttr>(attr);
      auto &group = partialState ? partial : on;
      auto &expression = group.emplace_back(state.getCondition());
      collect(expression, true);
      if (auto port = state.getInputPort()) {
        auto &input = switchInputs[portIndices.find(port)->second];
        auto &expressions = partialState ? input.partial : input.on;
        expressions.push_back(expression);
        input.references.insert(expression.references.begin(),
                                expression.references.end());
      }
    };
    for (auto attr : domain.getOn())
      addState(attr, /*partialState=*/false);
    if (auto states = domain.getPartialAttr())
      for (auto attr : states)
        addState(attr, /*partialState=*/true);
    collect(off, false);
    if (auto states = domain.getErrorsAttr())
      for (auto attr : states) {
        errors.emplace_back(cast<upf::SwitchStateAttr>(attr).getCondition());
        collect(errors.back(), false);
      }
  }
  Value any(OpBuilder &b, Location loc, Value context,
            ArrayRef<Expression> expressions) const {
    Value result = arith::ConstantIntOp::create(b, loc, 0, 1);
    for (const auto &expression : expressions)
      result = arith::OrIOp::create(
          b, loc, result, expression.predicate(b, loc, context, descriptors));
    return result;
  }
  Value knownOn(OpBuilder &b, Location loc, Value context,
                ArrayRef<upf::ExpressionTokenAttr> references) const {
    // IEEE 1801-2018 6.22: use the references before expression folding.
    // Any X/Z object referenced by ON/PARTIAL contributes UNDETERMINED, even
    // when masked by a constant or in an inactive ON/PARTIAL state. Unused,
    // OFF-only and ERROR-only controls do not participate in this knownness
    // check.
    Value result = arith::ConstantIntOp::create(b, loc, 1, 1);
    for (auto token : references) {
      Value value = Expression::reference(b, loc, context, descriptors, token);
      auto logic = sim::LogicType::get(b.getContext(), 1);
      Value x = logicConstant(b, loc, logic, false, true);
      Value z = logicConstant(b, loc, logic, true, true);
      Value count = sim::SimLogicCountBitsOp::create(b, loc, b.getI32Type(),
                                                     value, ValueRange{x, z});
      Value known =
          arith::CmpIOp::create(b, loc, arith::CmpIPredicate::eq, count,
                                arith::ConstantIntOp::create(b, loc, 0, 32));
      result = arith::AndIOp::create(b, loc, result, known);
    }
    return result;
  }
  Value normal(OpBuilder &b, Location loc, Value context,
               bool inlineOutput = true) const {
    if (inherited)
      return inherited->normal(b, loc, context, inlineOutput);
    if (!policies.empty()) {
      Value result = arith::ConstantIntOp::create(b, loc, 1, 1);
      for (auto policy : policies) {
        Value selected =
            readPowerStateSelection(b, loc, context, stateControls, policy);
        auto value = evaluateSupplySet(
            policy, b, loc, context, descriptors,
            [&](FlatSymbolRefAttr ref) -> Value {
              auto source = supplies.lookup(ref.getValue());
              // Evaluate our output inline, preserving clock/NBA ordering when
              // source voltage or controls changed in this same activation.
              if (inlineOutput && input && source.id == power.id)
                return drivenSupply(b, loc, context);
              return readSupplyStorage(b, loc, context, source);
            },
            nullptr, selected);
        result = arith::AndIOp::create(b, loc, result, value.normal);
      }
      return result;
    }
    auto fullValue = [&](Value value) -> Value {
      Value state = interpretedSupplyState(b, loc, value, translation);
      return arith::CmpIOp::create(b, loc, arith::CmpIPredicate::eq, state,
                                   arith::ConstantIntOp::create(b, loc, 1, 32));
    };
    auto full = [&](Descriptor supply) -> Value {
      return fullValue(readSupplyStorage(b, loc, context, supply));
    };
    // Legacy textual IR without supply sets still interprets the computed
    // output state, including current-limited contributions (6.22/6.47).
    Value result = input && inlineOutput
                       ? fullValue(drivenSupply(b, loc, context))
                       : full(power);
    // IEEE 1801-2018 4.7.4: every required primary function must be FULL_ON.
    // Ground at zero volts is powered; voltage itself is not an ON predicate.
    if (ground)
      result = arith::AndIOp::create(b, loc, result, full(*ground));
    for (auto supply : required)
      if (supply.id != power.id && (!ground || supply.id != ground->id))
        result = arith::AndIOp::create(b, loc, result, full(supply));
    return result;
  }
  unsigned inputCount() const {
    return switchInputs.empty() ? 1 : switchInputs.size();
  }
  Descriptor inputAt(unsigned index) const {
    return switchInputs.empty() ? *input : switchInputs[index].supply;
  }
  const PowerCondition *producerAt(unsigned index) const {
    return switchInputs.empty() ? upstream : switchInputs[index].producer;
  }
  void setProducer(unsigned index, const PowerCondition *producer) {
    if (switchInputs.empty())
      upstream = producer;
    else
      switchInputs[index].producer = producer;
  }
  void gatherInputs(SmallVectorImpl<Descriptor> &result) const {
    if (input)
      for (unsigned index = 0; index < inputCount(); ++index)
        result.push_back(inputAt(index));
  }
  Value drivenSupply(OpBuilder &b, Location loc, Value context) const {
    if (switchInputs.empty() && !upstream)
      return switchOutput(b, loc, context,
                          readSupplyStorage(b, loc, context, *input));
    // IEEE 1801-2018 9.2.2/9.2.3 (upf.txt:14149-14154,14204-14214):
    // evaluate each dependency before its consumer so inline reads agree
    // with propagation through the network before monitor dispatch.
    SmallVector<std::pair<const PowerCondition *, unsigned>> pending{{this, 0}};
    llvm::DenseMap<const PowerCondition *, Value> outputs;
    while (!pending.empty()) {
      const auto *stage = pending.back().first;
      unsigned &next = pending.back().second;
      if (next < stage->inputCount()) {
        auto producer = stage->producerAt(next++);
        if (producer && !outputs.contains(producer))
          pending.push_back({producer, 0});
        continue;
      }
      auto read = [&](unsigned index) {
        if (auto producer = stage->producerAt(index))
          return outputs.find(producer)->second;
        return readSupplyStorage(b, loc, context, stage->inputAt(index));
      };
      Value output = stage->switchInputs.empty()
                         ? stage->switchOutput(b, loc, context, read(0))
                         : stage->mergeSwitchInputs(b, loc, context, read);
      outputs.try_emplace(stage, output);
      pending.pop_back();
    }
    return outputs.find(this)->second;
  }
  Value switchOutput(OpBuilder &b, Location loc, Value context,
                     Value value) const {
    auto integer = [&](int64_t v) -> Value {
      return arith::ConstantIntOp::create(b, loc, v, 64);
    };
    Value state = arith::AndIOp::create(b, loc, value, integer(3));
    // 6.22: ON passes the input; PARTIAL degrades only FULL_ON. A full
    // contribution wins over a partial one from this same input supply.
    Value degraded = arith::SelectOp::create(
        b, loc,
        arith::CmpIOp::create(b, loc, arith::CmpIPredicate::eq, state,
                              integer(1)),
        integer(2), state);
    Value output = arith::SelectOp::create(
        b, loc, any(b, loc, context, partial), degraded, integer(0));
    output = arith::SelectOp::create(b, loc, any(b, loc, context, on), state,
                                     output);
    Value notOff = arith::CmpIOp::create(b, loc, arith::CmpIPredicate::ne,
                                         state, integer(0));
    Value knownControl = knownOn(b, loc, context, onReferences.getArrayRef());
    Value one = arith::ConstantIntOp::create(b, loc, 1, 1);
    Value unknown = arith::XOrIOp::create(b, loc, knownControl, one);
    unknown = arith::AndIOp::create(b, loc, unknown, notOff);
    // IEEE 1801-2018 6.22: unknown ON/PARTIAL controls contribute UNDETERMINED
    // only when the input is not OFF. ERROR and explicit OFF conflicts take
    // precedence regardless of the input state.
    Value invalid = any(b, loc, context, errors);
    if (!off.nodes.empty())
      invalid =
          arith::OrIOp::create(b, loc, invalid, conflict(b, loc, context));
    invalid = arith::OrIOp::create(b, loc, invalid, unknown);
    output = arith::SelectOp::create(b, loc, invalid, integer(3), output);
    Value powered = arith::CmpIOp::create(b, loc, arith::CmpIPredicate::eq,
                                          output, integer(1));
    Value partial = arith::CmpIOp::create(b, loc, arith::CmpIPredicate::eq,
                                          output, integer(2));
    powered = arith::OrIOp::create(b, loc, powered, partial);
    Value volts = arith::AndIOp::create(b, loc, value, integer(0x3fffffffcULL));
    volts = arith::SelectOp::create(b, loc, powered, volts, integer(0));
    return arith::OrIOp::create(b, loc, output, volts);
  }
  static constexpr int64_t offState = 0, fullState = 1, partialState = 2,
                           unknownState = 3;
  struct SwitchContribution {
    Value full, partial, voltage, invalid;
  };
  SwitchContribution inputContribution(OpBuilder &b, Location loc,
                                       Value context, const SwitchInput &route,
                                       Value value) const {
    // IEEE 1801-2018 6.22 (upf.txt:7491-7499) calculates each input's
    // contribution independently, including unknown controls and current
    // limiting.
    constexpr int64_t stateMask = 3, voltageMask = 0x3fffffffcULL;
    auto integer = [&](int64_t value) -> Value {
      return arith::ConstantIntOp::create(b, loc, value, 64);
    };
    auto equals = [&](Value value, int64_t state) -> Value {
      return arith::CmpIOp::create(b, loc, arith::CmpIPredicate::eq, value,
                                   integer(state));
    };
    Value state = arith::AndIOp::create(b, loc, value, integer(stateMask));
    Value inputFull = equals(state, fullState);
    Value partialValue = integer(partialState);
    Value degraded =
        arith::SelectOp::create(b, loc, inputFull, partialValue, state);
    Value partialEnabled = any(b, loc, context, route.partial);
    Value offValue = integer(offState);
    Value contribution =
        arith::SelectOp::create(b, loc, partialEnabled, degraded, offValue);
    contribution = arith::SelectOp::create(
        b, loc, any(b, loc, context, route.on), state, contribution);
    Value one = arith::ConstantIntOp::create(b, loc, 1, 1);
    Value unknownControl = arith::XOrIOp::create(
        b, loc, knownOn(b, loc, context, route.references.getArrayRef()), one);
    Value inputOn = arith::XOrIOp::create(b, loc, equals(state, offState), one);
    Value unknown = arith::AndIOp::create(b, loc, unknownControl, inputOn);
    Value invalid = arith::OrIOp::create(
        b, loc, unknown, equals(contribution, unknownState));
    return {equals(contribution, fullState), equals(contribution, partialState),
            arith::AndIOp::create(b, loc, value, integer(voltageMask)), invalid};
  }

  Value mergeSwitchInputs(OpBuilder &b, Location loc, Value context,
                          llvm::function_ref<Value(unsigned)> read) const {
    auto integer = [&](int64_t value) -> Value {
      return arith::ConstantIntOp::create(b, loc, value, 64);
    };
    auto bit = [&](bool value) -> Value {
      return arith::ConstantIntOp::create(b, loc, value, 1);
    };
    Value invalid = any(b, loc, context, errors);
    if (!off.nodes.empty())
      invalid =
          arith::OrIOp::create(b, loc, invalid, conflict(b, loc, context));
    Value sawFull = bit(false), sawPartial = bit(false), volts = integer(0);
    for (auto [index, route] : llvm::enumerate(switchInputs)) {
      // IEEE 1801-2018 6.22 (upf.txt:7501-7512) merges the powered
      // contributions. OFF has no defined voltage to compare.
      auto source = inputContribution(b, loc, context, route, read(index));
      Value powered =
          arith::OrIOp::create(b, loc, source.full, source.partial);
      Value previous = arith::OrIOp::create(b, loc, sawFull, sawPartial);
      Value different = arith::CmpIOp::create(
          b, loc, arith::CmpIPredicate::ne, volts, source.voltage);
      Value compare = arith::AndIOp::create(b, loc, previous, powered);
      invalid = arith::OrIOp::create(
          b, loc, invalid, arith::AndIOp::create(b, loc, compare, different));
      invalid = arith::OrIOp::create(b, loc, invalid, source.invalid);
      volts = arith::SelectOp::create(b, loc, powered, source.voltage, volts);
      sawFull = arith::OrIOp::create(b, loc, sawFull, source.full);
      sawPartial = arith::OrIOp::create(b, loc, sawPartial, source.partial);
    }
    Value partialValue = integer(partialState);
    Value offValue = integer(offState);
    Value partialOrOff =
        arith::SelectOp::create(b, loc, sawPartial, partialValue, offValue);
    Value state = arith::SelectOp::create(
        b, loc, sawFull, integer(fullState), partialOrOff);
    Value result = arith::OrIOp::create(b, loc, state, volts);
    return arith::SelectOp::create(b, loc, invalid, integer(unknownState),
                                  result);
  }
  Value conflict(OpBuilder &b, Location loc, Value context) const {
    Value active = arith::OrIOp::create(b, loc, any(b, loc, context, on),
                                        any(b, loc, context, partial));
    return arith::AndIOp::create(b, loc, active,
                                 off.predicate(b, loc, context, descriptors));
  }
};
Value logicSelect(OpBuilder &b, Location loc, Value condition, Value yes,
                  Value no) {
  Value logic = sim::SimLogicFromBitsOp::create(
      b, loc, sim::LogicType::get(b.getContext(), 1), condition);
  return sim::SimLogicMuxOp::create(b, loc, yes.getType(), logic, yes, no);
}
bool levelProcess(sim::EntryKind kind) {
  return kind == sim::EntryKind::AlwaysComb ||
         kind == sim::EntryKind::AlwaysLatch ||
         kind == sim::EntryKind::Continuous ||
         kind == sim::EntryKind::PortInput ||
         kind == sim::EntryKind::PortInitialize;
}
LogicalResult synchronousHelper(sim::SimCallOp call) {
  // IEEE 1801-2018 9.5.3: a guarded activation can call a synchronous helper,
  // but work queued by that helper needs separate power-loss cancellation.
  // Inspect the complete direct-call closure, including recursive functions.
  SmallVector<sim::SimCallOp> pending{call};
  llvm::DenseSet<Operation *> visited;
  while (!pending.empty()) {
    auto site = pending.pop_back_val();
    auto target = SymbolTable::lookupNearestSymbolFrom<sim::SimFuncOp>(
        site, site.getCalleeAttr());
    if (!target || target.getEntryKind() != sim::EntryKind::Function ||
        target.getBody().empty())
      return site.emitError("UPF calls require a defined synchronous helper");
    if (!visited.insert(target).second)
      continue;
    WalkResult result = target.walk([&](Operation *op) {
      if (auto nested = dyn_cast<sim::SimCallOp>(op)) {
        pending.push_back(nested);
        return WalkResult::advance();
      }
      // IEEE 1801-2018 11.2.3.2.6 samples synchronously. Its conditional
      // diagnostic records failure but queues no work needing cancellation.
      // Keep the op's scheduler/IO effects for optimization and error handling.
      // A snapshot flush publishes that helper's completed synchronous
      // write. It leaves no asynchronous work owned by the helper.
      // Ordinary-write lowering attaches the caller's lifetime to NBAs.
      if (isa<sim::SimSupplyReadOp, sim::SimEventSnapshotFlushOp,
              sim::SimNBAEnqueueOp>(op))
        return WalkResult::advance();
      if (isa<sim::SimSupplyControlOp, sim::SimSupplyStateSetOp,
              upf::UPFSetPowerStateOp>(op)) {
        op->emitError("power-control calls from a switched actor require "
                      "caller-continuation analysis and are not implemented");
        return WalkResult::interrupt();
      }
      bool asynchronous =
          sim::isSuspensionOp(op) || analysis::mayRunForeignDesignCode(op) ||
          isa<sim::SimSpawnOp, sim::SimTaskCallOp,
              sim::SimClassVirtualTaskCallOp, sim::SimClassDirectCallOp,
              sim::SimClassVirtualCallOp>(op);
      if (auto interface = dyn_cast<MemoryEffectOpInterface>(op)) {
        SmallVector<MemoryEffects::EffectInstance> effects;
        interface.getEffects(effects);
        asynchronous |= llvm::any_of(effects, [](const auto &effect) {
          return !isa<MemoryEffects::Read>(effect.getEffect()) &&
                 isa<sim::SchedulerResource, sim::ProcessResource>(
                     effect.getResource());
        });
      }
      if (asynchronous) {
        op->emitError(
            "asynchronous work in a UPF helper call is not implemented");
        return WalkResult::interrupt();
      }
      return WalkResult::advance();
    });
    if (result.wasInterrupted())
      return failure();
  }
  return success();
}
struct AcknowledgmentIDs {
  uint64_t net = 0, driver = 0;
};

struct Lowering {
  sim::SimDesignOp design;
  OpBuilder builder;
  uint64_t nextStorage = 0, nextUnit = 0;
  llvm::StringMap<Descriptor> descriptors;
  llvm::StringMap<Descriptor> supplies;
  PowerStateControls stateControls;
  llvm::DenseMap<uint64_t, std::unique_ptr<PowerCondition>> computed;
  SmallVector<SupplyTableEntry> supplyTable;
  llvm::DenseMap<uint64_t, std::string> unitPaths;
  llvm::DenseMap<uint64_t, std::string> scopePaths;
  llvm::DenseMap<uint64_t, sim::SimCodeUnitDeclOp> units;
  llvm::DenseSet<uint64_t> referencedStorage, immutableSupplies,
      implementedSupplies;
  PortSupplyAnalysis &portSupplies;
  bool preserveStorage;
  llvm::StringMap<uint64_t> unitIDs;
  sim::SimFuncOp root;
  std::unique_ptr<ReferenceWindows> nbaWindows;
  std::unique_ptr<ClockSnapshots> clocks;
  std::optional<AcknowledgmentIDs> acknowledgmentIDs;
  SmallVector<sim::SimFuncOp> originalFunctions;
  llvm::DenseSet<uint64_t> originalStorage;
  SmallVector<WriteDomain, 1> writeDomains;
  SmallVector<RetentionWrite> retainedWrites;
  RetentionPlans retentionPlans;
  Lowering(sim::SimDesignOp design, bool preserveStorage,
           PortSupplyAnalysis &portSupplies)
      : design(design), builder(design.getContext()),
        portSupplies(portSupplies), preserveStorage(preserveStorage) {
    for (auto scope : design.getOps<sim::SimScopeDeclOp>())
      if (auto name = scope.getHierarchicalName())
        scopePaths[scope.getId()] = name->str();
    for (auto decl : design.getOps<sim::SimStorageDeclOp>()) {
      nextStorage = std::max(nextStorage, decl.getId() + 1);
      originalStorage.insert(decl.getId());
      if (auto name = decl.getHierarchicalName())
        descriptors[*name] = {decl.getId(), decl.getType()};
    }
    for (auto decl : design.getOps<sim::SimNetDeclOp>())
      if (auto name = decl.getHierarchicalName())
        descriptors[*name] = {decl.getId(), decl.getType(), true};
    for (auto decl : design.getOps<sim::SimCodeUnitDeclOp>()) {
      nextUnit = std::max(nextUnit, decl.getId() + 1);
      unitPaths[decl.getId()] = decl.getHierarchicalName().str();
      units[decl.getId()] = decl;
      unitIDs[decl.getHierarchicalName()] = decl.getId();
    }
    for (auto fn : design.getOps<sim::SimFuncOp>()) {
      originalFunctions.push_back(fn);
      if (fn.getEntryKind() == sim::EntryKind::RootInitializer)
        root = fn;
    }
    if (!preserveStorage)
      collectReferencedStorage();
    if (root)
      clocks = std::make_unique<ClockSnapshots>(
          ClockSnapshotOptions{root,
                               [&](Location loc, StringRef name, Type type) {
                                 return storage(loc, name, type);
                               },
                               [&](Location loc, StringRef name,
                                   ArrayRef<Type> inputs, sim::EntryKind kind) {
                                 return function(loc, name, inputs, kind);
                               }});
  }
  LogicalResult driveUndrivenPorts(ArrayRef<upf::UPFDomainOp> domains) {
    if (design.getOps<sim::SimPortDeclOp>().empty())
      return success();
    analysis::NetConnectivityAnalysis connectivity(design);
    llvm::DenseSet<uint64_t> rootScopes;
    llvm::DenseMap<uint64_t, sim::SimNetDeclOp> nets;
    llvm::DenseMap<uint64_t, llvm::BitVector> driven;
    for (auto scope : design.getOps<sim::SimScopeDeclOp>())
      if (!scope.getParent())
        rootScopes.insert(scope.getId());
    // SV lowering puts the elaborated top modules directly under its
    // synthetic root. Hand-written IR can also place a module at the root.
    llvm::DenseSet<uint64_t> primaryScopes = rootScopes;
    for (auto scope : design.getOps<sim::SimScopeDeclOp>())
      if (auto parent = scope.getParent();
          parent && rootScopes.contains(*parent))
        primaryScopes.insert(scope.getId());
    auto markDriven = [&](uint64_t id, uint64_t low, uint64_t width) {
      auto net = nets.find(id);
      if (net == nets.end())
        return;
      auto totalWidth = sim::getPackedWidth(net->second.getType());
      if (!totalWidth)
        return;
      auto &bits = driven.try_emplace(id, *totalWidth).first->second;
      bits.set(low, low + width);
    };
    for (auto net : design.getOps<sim::SimNetDeclOp>())
      nets.try_emplace(net.getId(), net);
    // We assume the HDL pull and supply defaults count as structural drivers
    // under 4.6.4 (upf.txt:2380-2386), which leaves implicit HDL sources open
    // to interpretation. This preserves their built-in values.
    for (auto net : design.getOps<sim::SimNetDeclOp>()) {
      switch (net.getResolutionKind()) {
      case sim::NetResolutionKind::Tri0:
      case sim::NetResolutionKind::Tri1:
      case sim::NetResolutionKind::Supply0:
      case sim::NetResolutionKind::Supply1:
        if (auto width = sim::getPackedWidth(net.getType()))
          markDriven(net.getId(), 0, *width);
        break;
      default:
        break;
      }
    }
    uint64_t nextDriver = 0;
    for (auto driver : design.getOps<sim::SimDriverDeclOp>()) {
      nextDriver = std::max(nextDriver, driver.getId() + 1);
      if (auto width = sim::getPackedWidth(driver.getType()))
        markDriven(driver.getNetId(), driver.getDrivenLow().value_or(0),
                   driver.getDrivenWidth().value_or(*width));
    }
    for (auto domain : domains)
      if (auto acks = domain.getAcknowledgmentsAttr())
        for (auto ack : acks.getAsRange<upf::SwitchAcknowledgmentAttr>())
          if (auto target = ack.getTarget()) {
            auto found = descriptors.find(target.getValue());
            if (found != descriptors.end() && found->second.net)
              markDriven(found->second.id, 0, 1);
          }
    for (auto connection : design.getOps<sim::SimPassSwitchDeclOp>()) {
      markDriven(connection.getLhsNetId(), connection.getLhsOffset(),
                 connection.getWidth());
      // A MOS/CMOS channel contributes only to its output on the left.
      auto directed = connection->getAttrOfType<BoolAttr>("directed");
      if (!directed || !directed.getValue())
        markDriven(connection.getRhsNetId(), connection.getRhsOffset(),
                   connection.getWidth());
    }
    for (auto port : design.getOps<sim::SimPortDeclOp>())
      if (port.getSourceIsNet() && primaryScopes.contains(port.getScopeId()) &&
          port.getDirection() != sim::PortDirection::Output)
        if (auto width = sim::getPackedWidth(port.getType()))
          markDriven(port.getSourceId(), port.getSourceLow(), *width);

    auto hasDriver = [&](analysis::NetBit bit) {
      auto found = driven.find(bit.net);
      return found != driven.end() && found->second.test(bit.offset);
    };
    llvm::DenseSet<std::pair<uint64_t, uint64_t>> drivenConnections;
    auto canonicalKey = [&](analysis::NetBit bit) {
      auto member = connectivity.getCanonical(bit);
      return std::make_pair(member.net, member.offset);
    };
    for (auto bit : connectivity.getConnectedBits())
      if (hasDriver(bit))
        drivenConnections.insert(canonicalKey(bit));
    auto isDriven = [&](analysis::NetBit bit) {
      return hasDriver(bit) || drivenConnections.contains(canonicalKey(bit));
    };
    // IEEE 1801-2018 4.6.4 (upf.txt:2380-2386) models each undriven
    // internal logic port with an anonymous driver that always drives a
    // corrupted value. Use the collapsed HDL net to avoid adding two drivers
    // when several logical ports name the same bit.
    for (auto port : design.getOps<sim::SimPortDeclOp>()) {
      if (!port.getSourceIsNet() || primaryScopes.contains(port.getScopeId()) ||
          !sim::containsFourStateLeaf(port.getType()))
        continue;
      auto net = nets.lookup(port.getSourceId());
      auto logic = dyn_cast_or_null<sim::LogicType>(
          sim::getPackedScalarType(net.getType()));
      const uint64_t netId = net.getId();
      const uint64_t end =
          port.getSourceLow() + *sim::getPackedWidth(port.getType());
      uint64_t low = port.getSourceLow();
      while (low < end) {
        if (isDriven({netId, low})) {
          ++low;
          continue;
        }
        if (!root) {
          port.emitWarning("UPF default driver requires a design initializer");
          break;
        }
        if (net.getNettypeAttr()) {
          port.emitWarning(
              "UPF default driver is unavailable for user-defined net resolution");
          break;
        }
        if (!logic) {
          port.emitWarning("UPF default driver requires a packed four-state net");
          break;
        }
        uint64_t high = low;
        do {
          drivenConnections.insert(canonicalKey({netId, high}));
          ++high;
        } while (high < end && !isDriven({netId, high}));
        Location loc = port.getLoc();
        builder.setInsertionPoint(root);
        auto driver = sim::SimDriverDeclOp::create(
            builder, loc, nextDriver++, port.getScopeId(), netId, net.getType(),
            sim::Lifetime::Design, port.getHierarchicalNameAttr(),
            builder.getStringAttr("UPF default driver"),
            builder.getI64IntegerAttr(low),
            builder.getI64IntegerAttr(high - low));
        builder.setInsertionPointToStart(&root.getBody().front());
        auto planeType = builder.getIntegerType(logic.getWidth());
        APInt mask = APInt::getBitsSet(logic.getWidth(), low, high);
        Value value = sim::SimLogicConstantOp::create(
            builder, loc, logic, builder.getIntegerAttr(planeType, ~mask),
            builder.getIntegerAttr(planeType,
                                   APInt::getAllOnes(logic.getWidth())));
        if (net.getType() != logic)
          value = sim::SimPackedUnflattenOp::create(builder, loc, net.getType(),
                                                    value);
        store(builder, loc,
              handle(builder, loc, root.getArgument(0),
                     {driver.getId(), net.getType(), false, true}),
              value);
        markDriven(netId, low, high - low);
        low = high;
      }
    }
    return success();
  }
  void collectReferencedStorage() {
    SymbolTableCollection retentionSymbols;
    // SAIF bindings name observed roots outside any function body.
    for (auto storage : design.getOps<sim::SimStorageDeclOp>())
      if (sim::has<sim::metadata::TransitionObservable>(storage))
        referencedStorage.insert(storage.getId());
    design.walk([&](sim::SimContextStorageOp ref) {
      referencedStorage.insert(ref.getId());
    });
    for (auto fn : design.getOps<sim::SimFuncOp>())
      for (unsigned index = 0; index != fn.getNumArguments(); ++index) {
        if (!isa<sim::RefType>(fn.getArgumentTypes()[index]))
          continue;
        if (auto id = fn.getArgAttrOfType<IntegerAttr>(
                index, sim::metadata::DescriptorId::getNameStr()))
          referencedStorage.insert(id.getUInt());
      }
    for (auto anchor : design.getOps<sim::SimVPIObjectAnchorOp>())
      if (auto backing = anchor.getBackingAttr())
        if (backing.getKind() == sim::VPIObjectBackingKind::Storage)
          referencedStorage.insert(backing.getId().getInt());
    // UPF expressions can observe HDL state without an HDL reference. Keep
    // those roots, while declarations elided from executable/VPI use need no
    // corruption owner merely because they remain in source inventory.
    SmallVector<Attribute> attributes;
    for (Operation &op : design->getParentOp()->getRegion(0).front())
      if (isa<upf::UPFDomainOp, upf::UPFSupplySetOp, upf::UPFStateGroupOp>(
              op)) {
        for (auto attr : op.getAttrs())
          attributes.push_back(attr.getValue());
        if (auto domain = dyn_cast<upf::UPFDomainOp>(op))
          for (auto rule : isolationStrategies(domain))
            if (auto path = rule.getControl())
              if (auto found = descriptors.find(path.getValue());
                  found != descriptors.end())
                if (!found->second.net && !found->second.driver)
                  referencedStorage.insert(found->second.id);
      }
    llvm::DenseSet<Attribute> seen;
    while (!attributes.empty()) {
      Attribute attr = attributes.pop_back_val();
      if (!seen.insert(attr).second)
        continue;
      if (auto retention = dyn_cast<upf::RetentionAttr>(attr))
        if (retention.getNoRetention() ||
            upf::isStaticallyEmptyRetention(retention, design->getParentOp(),
                                            &retentionSymbols))
          continue;
      if (auto token = dyn_cast<upf::ExpressionTokenAttr>(attr))
        if (token.getOpcode() == upf::ExpressionOpcode::Control)
          if (auto found = descriptors.find(token.getControl().getValue());
              found != descriptors.end())
            if (!found->second.net && !found->second.driver)
              referencedStorage.insert(found->second.id);
      attr.walkImmediateSubElements(
          [&](Attribute child) { attributes.push_back(child); }, [](Type) {});
    }
  }
  sim::SimFuncOp function(Location loc, StringRef name, ArrayRef<Type> inputs,
                          sim::EntryKind kind) {
    builder.setInsertionPointToEnd(&design.getBody().front());
    uint64_t id = nextUnit++;
    sim::SimCodeUnitDeclOp::create(
        builder, loc, id, uint64_t{0}, kind, builder.getStringAttr(name),
        builder.getStringAttr(name), builder.getUnitAttr());
    SmallVector<NamedAttribute> attrs{
        builder.getNamedAttr("code_unit_id", builder.getI64IntegerAttr(id)),
        builder.getNamedAttr("internal", builder.getUnitAttr()),
        schedule::named<schedule::Field::DetachedRandom>(builder.getUnitAttr()),
        sim::named<sim::metadata::HierarchicalName>(
            builder.getStringAttr(name))};
    SmallVector<DictionaryAttr> args;
    for (size_t i = 0; i < inputs.size(); ++i)
      args.push_back(builder.getDictionaryAttr(
          {sim::named<sim::metadata::CaptureKind>(sim::CaptureKindAttr::get(
              builder.getContext(), i == 0 ? sim::CaptureKind::Context
                                           : sim::CaptureKind::Formal))}));
    auto fn = sim::SimFuncOp::create(builder, loc, name,
                                     builder.getFunctionType(inputs, {}), kind,
                                     attrs, args);
    SymbolTable::setSymbolVisibility(fn, SymbolTable::Visibility::Private);
    sim::mark<sim::metadata::Lowered>(fn);
    return fn;
  }
  Descriptor storage(Location loc, StringRef name, Type type) {
    builder.setInsertionPointToStart(&design.getBody().front());
    Descriptor result{nextStorage++, type};
    sim::SimStorageDeclOp::create(
        builder, loc, result.id, uint64_t{0}, type, sim::Lifetime::Design,
        builder.getStringAttr(name), builder.getStringAttr(name),
        schedule::ComputeObservabilityKindAttr{}, sim::VPITypeSemanticsAttr{});
    return result;
  }
  AcknowledgmentIDs &ackIDs() {
    if (!acknowledgmentIDs) {
      auto &ids = acknowledgmentIDs.emplace();
      for (auto net : design.getOps<sim::SimNetDeclOp>())
        ids.net = std::max(ids.net, net.getId() + 1);
      for (auto driver : design.getOps<sim::SimDriverDeclOp>())
        ids.driver = std::max(ids.driver, driver.getId() + 1);
    }
    return *acknowledgmentIDs;
  }
  Descriptor acknowledgmentDriver(Location loc, StringRef name,
                                   sim::SimNetDeclOp net) {
    builder.setInsertionPointAfter(net);
    uint64_t id = ackIDs().driver++;
    sim::SimDriverDeclOp::create(
        builder, loc, id, net.getScopeId(), net.getId(), net.getType(),
        sim::Lifetime::Design, builder.getStringAttr(name),
        builder.getStringAttr(name), builder.getI64IntegerAttr(0),
        builder.getI64IntegerAttr(1));
    return {id, net.getType(), false, true};
  }
  Value readSupply(Location loc, Value context, Descriptor supply) {
    if (auto found = computed.find(supply.id); found != computed.end())
      return found->second->drivenSupply(builder, loc, context);
    return readSupplyStorage(builder, loc, context, supply);
  }
  FailureOr<int64_t> acknowledgmentDelay(upf::SwitchAcknowledgmentAttr ack,
                                         Location loc) {
    if (auto ticks = ack.getDelayTicks())
      return ticks.getInt();
    if (auto duration = ack.getDelayFemtoseconds()) {
      auto precision = design.getTimePrecisionFs();
      if (!precision)
        return emitError(loc, "acknowledgment delay requires design time precision");
      auto ticks = std::round(
          static_cast<long double>(duration.getValueAsDouble()) / *precision);
      if (ticks > std::numeric_limits<int64_t>::max())
        return emitError(loc, "acknowledgment delay exceeds simulation time range");
      return static_cast<int64_t>(ticks);
    }
    return int64_t{0};
  }
  FailureOr<Descriptor> acknowledgmentDestination(Location loc, StringRef name,
                                                   StringAttr targetPath) {
    auto found = descriptors.find(targetPath.getValue());
    if (found == descriptors.end() ||
        sim::getPackedWidth(found->second.type) != 1)
      return emitError(loc, "acknowledgment requires a scalar logic target: ")
             << targetPath;
    if (!found->second.net)
      return found->second;
    auto nets = design.getOps<sim::SimNetDeclOp>();
    auto target = llvm::find_if(nets, [&](sim::SimNetDeclOp net) {
      return net.getId() == found->second.id;
    });
    if (target == nets.end() || (*target).getNettypeAttr())
      return emitError(loc, "acknowledgment requires built-in net resolution");
    return acknowledgmentDriver(loc, name, *target);
  }

  struct AcknowledgmentState {
    Descriptor mode, value;
  };
  enum : unsigned {
    acknowledgmentOff,
    acknowledgmentOn,
    acknowledgmentPartial,
    acknowledgmentError
  };

  Value acknowledgmentValue(Location loc, Value context, sim::LogicType logic,
                            const PowerCondition &condition,
                            const Expression &expression,
                            const std::optional<AcknowledgmentState> &history,
                            Value error) {
    Value bit = expression.predicate(builder, loc, context, descriptors);
    auto logicBit = [&](Value value) -> Value {
      return sim::SimLogicFromBitsOp::create(builder, loc, logic, value);
    };
    Value desired = logicBit(bit);
    if (!history)
      return desired;

    // IEEE 1801-2018 9.2.2 (upf.txt:14156-14186): entering PARTIAL
    // depends on whether the preceding logical state was ON or OFF.
    auto invert = [&](Value input) -> Value {
      return arith::XOrIOp::create(
          builder, loc, input, arith::ConstantIntOp::create(builder, loc, 1, 1));
    };
    auto modeConstant = [&](unsigned value) -> Value {
      return arith::ConstantIntOp::create(builder, loc, value, 2);
    };
    Value on = condition.any(builder, loc, context, condition.on);
    Value partial = condition.any(builder, loc, context, condition.partial);
    Value off = invert(arith::OrIOp::create(builder, loc, on, partial));
    Value modeRef = handle(builder, loc, context, history->mode);
    Value valueRef = handle(builder, loc, context, history->value);
    Value oldMode = load(builder, loc, modeRef);
    Value oldValue = load(builder, loc, valueRef);
    auto was = [&](unsigned value) -> Value {
      return arith::CmpIOp::create(builder, loc, arith::CmpIPredicate::eq,
                                   oldMode, modeConstant(value));
    };
    Value rising = arith::OrIOp::create(
        builder, loc, on,
        arith::AndIOp::create(builder, loc, partial, was(acknowledgmentOff)));
    Value falling = arith::OrIOp::create(
        builder, loc, off,
        arith::AndIOp::create(builder, loc, partial, was(acknowledgmentOn)));
    Value changed = logicSelect(
        builder, loc, rising, desired,
        logicSelect(builder, loc, falling, logicBit(invert(bit)), oldValue));
    desired = logicSelect(builder, loc, error, oldValue, changed);
    Value partialMode = modeConstant(acknowledgmentPartial);
    Value offMode = modeConstant(acknowledgmentOff);
    Value mode =
        arith::SelectOp::create(builder, loc, partial, partialMode, offMode);
    mode = arith::SelectOp::create(builder, loc, on,
                                  modeConstant(acknowledgmentOn), mode);
    mode = arith::SelectOp::create(builder, loc, error,
                                  modeConstant(acknowledgmentError), mode);
    store(builder, loc, modeRef, mode);
    store(builder, loc, valueRef, desired);
    return desired;
  }

  void initializeAcknowledgment(Location loc, sim::LogicType logic,
                                const Expression &expression,
                                const std::optional<AcknowledgmentState> &history,
                                Descriptor driver, sim::SimFuncOp monitor) {
    // Seed the delayed value before HDL startup. The publication gate still
    // applies auxiliary supply corruption when the monitor starts.
    builder.setInsertionPointToStart(&root.getBody().front());
    Value context = root.getArgument(0);
    Value initial = corrupt(builder, loc, logic);
    if (history) {
      Value bit = expression.predicate(builder, loc, context, descriptors);
      Value opposite = arith::XOrIOp::create(
          builder, loc, bit, arith::ConstantIntOp::create(builder, loc, 1, 1));
      initial = sim::SimLogicFromBitsOp::create(builder, loc, logic, opposite);
      Value modeRef = handle(builder, loc, context, history->mode);
      Value offMode =
          arith::ConstantIntOp::create(builder, loc, acknowledgmentOff, 2);
      store(builder, loc, modeRef, offMode);
      store(builder, loc, handle(builder, loc, context, history->value), initial);
    }
    store(builder, loc, handle(builder, loc, context, driver), initial);
    Operation *first = root.getBody().front().getTerminator();
    for (auto &op : root.getBody().front())
      if (isa<sim::SimSpawnOp>(op)) {
        first = &op;
        break;
      }
    builder.setInsertionPoint(first);
    sim::SimSpawnOp::create(builder, loc, monitor.getSymNameAttr(),
                            ValueRange{context}, ArrayAttr{}, ArrayAttr{});
  }

  LogicalResult lowerAcknowledgment(upf::UPFDomainOp domain,
                                    const PowerCondition &condition,
                                    upf::UPFSupplySetOp power,
                                    upf::SwitchAcknowledgmentAttr ack) {
    if (!ack.getTarget())
      return success();
    Location loc = condition.switchLocation;
    auto delay = acknowledgmentDelay(ack, loc);
    if (failed(delay))
      return failure();
    std::string name =
        (Twine("__upf_") + domain.getSymName() + ".ack." +
         ack.getName().getValue()).str();
    auto destination = acknowledgmentDestination(loc, name, ack.getTarget());
    if (failed(destination))
      return failure();

    auto logic = sim::LogicType::get(builder.getContext(), 1);
    auto delayedName = builder.getStringAttr(name + ".delayed");
    builder.setInsertionPointToStart(&design.getBody().front());
    auto delayed = sim::SimNetDeclOp::create(
        builder, loc, ackIDs().net++, uint64_t{0}, logic,
        sim::Lifetime::Design, delayedName, delayedName,
        schedule::ComputeObservabilityKindAttr{}, sim::NetResolutionKind::Wire,
        DenseI64ArrayAttr{}, sim::StrengthAttr{}, builder.getUnitAttr(),
        sim::VPITypeSemanticsAttr{}, FlatSymbolRefAttr{});
    Descriptor delayedNet{delayed.getId(), logic, true};
    Descriptor delayedDriver = acknowledgmentDriver(loc, name, delayed);
    Expression expression(ack.getExpression());
    std::optional<AcknowledgmentState> history;
    if (expression.controls.empty())
      history = AcknowledgmentState{
          storage(loc, name + ".mode", builder.getIntegerType(2)),
          storage(loc, name + ".value", logic)};
    auto contextType = sim::ContextType::get(builder.getContext());
    auto monitor = function(loc, name, {contextType}, sim::EntryKind::Always);
    sim::mark<sim::metadata::PowerMonitor>(monitor);
    auto *step = new Block;
    monitor.getBody().push_back(step);
    Value context = monitor.getArgument(0);
    builder.setInsertionPointToEnd(&monitor.getBody().front());
    cf::BranchOp::create(builder, loc, step);
    builder.setInsertionPointToEnd(step);

    Value error = condition.any(builder, loc, context, condition.errors);
    if (!condition.off.nodes.empty())
      error = arith::OrIOp::create(
          builder, loc, error, condition.conflict(builder, loc, context));
    Value desired = acknowledgmentValue(loc, context, logic, condition,
                                         expression, history, error);
    Value time = sim::SimTimeConstantOp::create(
        builder, loc, sim::TimeType::get(builder.getContext()),
        builder.getI64IntegerAttr(*delay));
    constexpr unsigned delaySite = 0;
    sim::SimDriverDriveInertialOp::create(
        builder, loc, handle(builder, loc, context, delayedDriver), desired,
        time, time, time, monitor.getCodeUnitIdAttr(),
        builder.getI32IntegerAttr(delaySite), builder.getBoolAttr(false),
        builder.getBoolAttr(false));

    Value selected =
        readPowerStateSelection(builder, loc, context, stateControls, power);
    auto state = evaluateSupplySet(
        power, builder, loc, context, descriptors,
        [&](FlatSymbolRefAttr ref) {
          return readSupply(loc, context, supplies.lookup(ref.getValue()));
        },
        nullptr, selected);
    Value noError = arith::XOrIOp::create(
        builder, loc, error, arith::ConstantIntOp::create(builder, loc, 1, 1));
    Value valid = arith::AndIOp::create(builder, loc, state.normal, noError);
    Value delayedRef = handle(builder, loc, context, delayedNet);
    Value delayedValue = load(builder, loc, delayedRef);
    Value corruptValue = corrupt(builder, loc, logic);
    Value value = logicSelect(builder, loc, valid, delayedValue, corruptValue);
    Type scalar = sim::getPackedScalarType(destination->type);
    if (isa<IntegerType>(scalar))
      value = sim::SimLogicToBitsOp::create(builder, loc, scalar, value);
    if (value.getType() != destination->type)
      value = sim::SimPackedUnflattenOp::create(builder, loc, destination->type,
                                               value);
    store(builder, loc, handle(builder, loc, context, *destination), value);

    SmallVector<Value> watched{delayedRef};
    std::set<std::tuple<uint64_t, bool, bool>> visited;
    auto watch = [&](Descriptor source) {
      if (visited.emplace(source.id, source.net, source.driver).second)
        watched.push_back(handle(builder, loc, context, source));
    };
    for (StringRef path : condition.controls)
      watch(descriptors.lookup(path));
    for (StringRef path : expression.controls)
      watch(descriptors.lookup(path));
    for (auto ref : getSupplySetReferences(power))
      for (auto source : supplyInputs(supplies.lookup(ref.getValue())))
        watch(source);
    for (auto token : getSupplySetControlReferences(power))
      watch(descriptors.lookup(token.getControl().getValue()));
    if (auto cell = findPowerStateSelection(stateControls, power))
      watch(*cell);
    sim::SimSuspendAnyOp::create(
        builder, loc, watched,
        builder.getDenseI32ArrayAttr(SmallVector<int32_t>(watched.size(), 0)),
        schedule::ContinuationSiteAttr{}, sim::EventRegionAttr{}, step);

    initializeAcknowledgment(loc, logic, expression, history, delayedDriver,
                             monitor);
    return success();
  }
  SmallVector<Descriptor> supplyInputs(Descriptor source) {
    SmallVector<Descriptor> result;
    std::set<std::tuple<uint64_t, bool, bool>> seen;
    SmallVector<Descriptor> pending{source};
    while (!pending.empty()) {
      Descriptor value = pending.pop_back_val();
      if (!seen.emplace(value.id, value.net, value.driver).second)
        continue;
      auto found = computed.find(value.id);
      if (value.net || value.driver || found == computed.end()) {
        result.push_back(value);
        continue;
      }
      // IEEE 1801-2018 9.2.2: computed state is observed at the source
      // publication, independently of the switch-monitor's dispatch order.
      const PowerCondition &condition = *found->second;
      for (auto path : condition.controls)
        pending.push_back(descriptors.lookup(path));
      condition.gatherInputs(pending);
      if (condition.ground)
        pending.push_back(*condition.ground);
      for (Descriptor input : condition.required)
        if (input.id != condition.power.id)
          pending.push_back(input);
      for (Descriptor input : condition.policyInputs)
        if (input.net || input.driver || input.id != condition.power.id)
          pending.push_back(input);
    }
    return result;
  }
  void spawnPowerStateMonitor(Location loc, sim::SimFuncOp monitor) {
    Operation *first = root.getBody().front().getTerminator();
    for (auto &op : root.getBody().front())
      if (isa<sim::SimSpawnOp>(op)) {
        first = &op;
        break;
      }
    builder.setInsertionPoint(first);
    sim::SimSpawnOp::create(builder, loc, monitor.getSymNameAttr(),
                            ValueRange{root.getArgument(0)}, ArrayAttr{},
                            ArrayAttr{});
  }

  LogicalResult monitorAssertions(ArrayRef<upf::UPFAssertionControlOp> rules) {
    SymbolTableCollection symbols;
    for (auto rule : rules) {
      if (!rule.getTargetsAttr())
        return rule.emitOpError("assertion selectors were not prepared");
      if (!rule.getTargetsAttr().empty() && !root)
        return rule.emitOpError("requires an executable design root");
      Expression condition(rule.getConditionAttr());
      for (auto token : condition.references) {
        StringRef path = token.getControl().getValue();
        auto found = descriptors.find(path);
        if (found == descriptors.end() ||
            sim::getPackedWidth(found->second.type) != token.getSourceWidth())
          return rule.emitOpError("invalid assertion control reference: ")
                 << path;
      }
      // Share a monitor among assertions using the same condition.
      llvm::MapVector<FlatSymbolRefAttr, SmallVector<uint64_t>> groups;
      for (auto target :
           rule.getTargetsAttr().getAsRange<upf::AssertionTargetAttr>())
        groups[target.getDomain()].push_back(target.getId());
      for (auto &group : groups) {
        FlatSymbolRefAttr domainRef = group.first;
        ArrayRef<uint64_t> ids = group.second;
        SmallVector<Descriptor> dependencies;
        upf::UPFSupplySetOp primary;
        if (domainRef) {
          auto domain = symbols.lookupNearestSymbolFrom<upf::UPFDomainOp>(
              rule, domainRef);
          if (domain && domain.getPrimaryAttr())
            primary = symbols.lookupNearestSymbolFrom<upf::UPFSupplySetOp>(
                domain, domain.getPrimaryAttr());
          if (!primary)
            return rule.emitOpError("controlling domain has no primary supply");
          for (auto ref : getSupplySetReferences(primary))
            dependencies.push_back(supplies.lookup(ref.getValue()));
          for (auto token : getSupplySetControlReferences(primary))
            dependencies.push_back(
                descriptors.lookup(token.getControl().getValue()));
          if (auto selection = findPowerStateSelection(stateControls, primary))
            dependencies.push_back(*selection);
        } else {
          for (StringRef path : condition.controls)
            dependencies.push_back(descriptors.lookup(path));
        }

        Location loc = rule.getLoc();
        auto monitor = function(
            loc, (Twine("__upf_assertion_control.") + Twine(nextUnit)).str(),
            {sim::ContextType::get(builder.getContext())},
            sim::EntryKind::Always);
        sim::mark<sim::metadata::PowerMonitor>(monitor);
        auto &body = monitor.getBody();
        Block &entry = body.front();
        auto *loop = new Block, *changed = new Block, *activate = new Block;
        auto *resume = new Block, *wait = new Block;
        for (Block *block : {loop, changed, activate, resume, wait})
          body.push_back(block);
        Value previous = loop->addArgument(builder.getI1Type(), loc);
        Value context = entry.getArgument(0);
        builder.setInsertionPointToEnd(&entry);
        Value inactive = arith::ConstantIntOp::create(builder, loc, 0, 1);
        cf::BranchOp::create(builder, loc, loop, ValueRange{inactive});
        builder.setInsertionPointToEnd(loop);
        Value active;
        if (primary) {
          // IEEE 1801-2018 6.55 (upf.txt:12213–12222): use the published
          // primary supply's simstate, even for another controlled domain.
          Value selected = readPowerStateSelection(
              builder, loc, context, stateControls, primary);
          auto state = evaluateSupplySet(
              primary, builder, loc, context, descriptors,
              [&](FlatSymbolRefAttr ref) {
                auto supply = supplies.lookup(ref.getValue());
                Value reference = handle(builder, loc, context, supply);
                return load(builder, loc, reference);
              },
              nullptr, selected);
          Value one = arith::ConstantIntOp::create(builder, loc, 1, 1);
          active = arith::XOrIOp::create(builder, loc, state.normal, one);
        } else {
          if (condition.nodes.empty())
            return rule.emitOpError("missing assertion activation condition");
          active = condition.predicate(builder, loc, context, descriptors);
        }
        Value edge = arith::XOrIOp::create(builder, loc, active, previous);
        cf::CondBranchOp::create(builder, loc, edge, changed, wait);
        builder.setInsertionPointToEnd(changed);
        cf::CondBranchOp::create(builder, loc, active, activate, resume);

        using Action = sim::AssertionControlAction;
        auto apply = [&](Action action) {
          for (uint64_t id : ids)
            sim::SimAssertionControlOp::create(builder, loc, context, action,
                                               id);
        };
        builder.setInsertionPointToEnd(activate);
        if (rule.getKind() == "kill")
          apply(Action::UPFKill);
        else
          apply(rule.getKind() == "suspend" ? Action::UPFSuspend
                                             : Action::UPFReset);
        cf::BranchOp::create(builder, loc, wait);
        builder.setInsertionPointToEnd(resume);
        if (rule.getKind() != "kill")
          apply(Action::UPFResume);
        cf::BranchOp::create(builder, loc, wait);

        builder.setInsertionPointToEnd(wait);
        std::set<std::tuple<uint64_t, bool, bool>> watched;
        SmallVector<Value> arguments;
        for (Descriptor dependency : dependencies)
          if (watched.emplace(dependency.id, dependency.net, dependency.driver)
                  .second)
            arguments.push_back(handle(builder, loc, context, dependency));
        if (arguments.empty()) {
          sim::SimReturnOp::create(builder, loc, ValueRange{});
        } else {
          auto edges = builder.getDenseI32ArrayAttr(
              SmallVector<int32_t>(arguments.size(), 0));
          arguments.push_back(active);
          sim::SimSuspendAnyOp::create(
              builder, loc, arguments, edges, schedule::ContinuationSiteAttr{},
              sim::EventRegionAttr{}, loop);
        }
        spawnPowerStateMonitor(loc, monitor);
      }
      rule.erase();
    }
    return success();
  }

  LogicalResult monitorStates(ArrayRef<upf::UPFSupplySetOp> sets,
                              ArrayRef<upf::UPFStateTransitionsOp> transitions) {
    llvm::StringMap<upf::UPFStateTransitionsOp> bySet;
    SymbolTableCollection symbols;
    for (auto catalog : transitions) {
      if (failed(catalog.verifySymbolUses(symbols)))
        return failure();
      if (!bySet.try_emplace(catalog.getObject(), catalog).second)
        return catalog.emitError("requires one transition catalog per object");
    }
    for (auto set : sets) {
      auto catalog = bySet.lookup(set.getSymName());
      bool checksTransitions =
          catalog &&
          (catalog.getComplete() ||
           llvm::any_of(
               catalog.getTransitions().getAsRange<upf::StateTransitionAttr>(),
               [](upf::StateTransitionAttr row) { return row.getIllegal(); }));
      if ((!set.getStatesAttr() || set.getStatesAttr().empty()) &&
          !checksTransitions)
        continue;
      Location loc = set.getLoc();
      auto monitor = function(loc, "__upf_states." + set.getSymName().str(),
                              {sim::ContextType::get(builder.getContext())},
                              sim::EntryKind::Always);
      sim::mark<sim::metadata::PowerMonitor>(monitor);
      auto &entry = monitor.getBody().front();
      auto *loop = new Block, *wait = new Block;
      monitor.getBody().push_back(loop);
      monitor.getBody().push_back(wait);
      builder.setInsertionPointToEnd(&entry);
      Value context = entry.getArgument(0);
      cf::BranchOp::create(builder, loc, loop);
      builder.setInsertionPointToEnd(loop);
      PowerStateActivities activeStates;
      Value selected =
          readPowerStateSelection(builder, loc, context, stateControls, set);
      auto state = evaluateSupplySet(
          set, builder, loc, context, descriptors,
          [&](FlatSymbolRefAttr ref) {
            auto supply = supplies.lookup(ref.getValue());
            if (auto condition = computed.find(supply.id);
                condition != computed.end())
              return condition->second->drivenSupply(builder, loc, context);
            return readSupplyStorage(builder, loc, context, supply);
          },
          checksTransitions ? &activeStates : nullptr, selected);
      auto report = [&](Value error, StringRef reason, StringRef clause) {
        auto *message = new Block, *next = new Block;
        monitor.getBody().push_back(message);
        monitor.getBody().push_back(next);
        cf::CondBranchOp::create(builder, loc, error, message, next);
        builder.setInsertionPointToEnd(message);
        sim::SimErrorOp::create(builder, loc, context);
        Value text = sim::SimBytesConstantOp::create(
            builder, loc,
            "UPF supply set " + set.getSymName().str() + ": " + reason.str() +
                " (IEEE 1801-2018 " + clause.str() + ")");
        sim::SimDisplayOp::create(
            builder, loc, context,
            arith::ConstantIntOp::create(builder, loc, 0x80000002u, 32),
            ValueRange{text}, true, sim::Radix::Decimal,
            builder.getDenseI32ArrayAttr({0}), StringAttr{}, StringAttr{},
            IntegerAttr{}, IntegerAttr{});
        cf::BranchOp::create(builder, loc, next);
        builder.setInsertionPointToEnd(next);
      };
      // 4.7.3/6.5.6(n): diagnose overlap/illegality independently. An illegal
      // NORMAL row still has NORMAL behavior; only current ERROR corrupts.
      report(state.conflict, "overlapping power states", "4.7.3/9.3.2");
      report(state.illegal, "illegal power state", "6.5.6n");
      if (state.supplyMismatch)
        report(state.supplyMismatch,
               "active power state has a false supply expression", "9.3.2");
      if (checksTransitions) {
        auto allocate = [&](Location loc, StringRef name, Type type) {
          return storage(loc, name, type);
        };
        // 9.3.2 (14374): the OFF fallback precludes UNDEFINED for supply sets.
        monitorPowerStateTransitions(builder, catalog, context, activeStates,
                                     false, allocate, report);
      }
      cf::BranchOp::create(builder, loc, wait);
      builder.setInsertionPointToEnd(wait);
      std::set<std::tuple<uint64_t, bool, bool>> ids;
      SmallVector<Value> watched;
      auto watch = [&](Descriptor supply) {
        if (ids.emplace(supply.id, supply.net, supply.driver).second)
          watched.push_back(handle(builder, loc, context, supply));
      };
      for (auto ref : getSupplySetReferences(set)) {
        auto supply = supplies.lookup(ref.getValue());
        if (auto condition = computed.find(supply.id);
            condition != computed.end()) {
          SmallVector<Descriptor> inputs;
          condition->second->gatherInputs(inputs);
          for (auto input : inputs)
            watch(input);
          for (auto path : condition->second->controls)
            watch(descriptors.lookup(path));
        } else
          watch(supply);
      }
      for (auto token : getSupplySetControlReferences(set))
        watch(descriptors.lookup(token.getControl().getValue()));
      if (auto cell = findPowerStateSelection(stateControls, set))
        watch(*cell);
      if (watched.empty())
        sim::SimReturnOp::create(builder, loc, ValueRange{});
      else
        sim::SimSuspendAnyOp::create(
            builder, loc, watched,
            builder.getDenseI32ArrayAttr(
                SmallVector<int32_t>(watched.size(), 0)),
            schedule::ContinuationSiteAttr{}, sim::EventRegionAttr{}, loop);
      spawnPowerStateMonitor(loc, monitor);
    }
    return success();
  }
  LogicalResult monitorReplay(upf::UPFDomainOp controller,
                              upf::UPFDomainOp owner, unsigned ordinal,
                              ArrayRef<sim::SimSpawnOp> initialBlocks) {
    Location loc = controller.getLoc();
    auto publishedPolicy = [&](upf::UPFDomainOp domain,
                               std::optional<PowerCondition> &local) {
      auto &condition =
          local.emplace(domain, descriptors, supplies, stateControls);
      if (domain.getAnonymousParentAttr())
        if (auto source = computed.find(condition.power.id);
            source != computed.end())
          return source->second.get();
      return &condition;
    };
    std::optional<PowerCondition> controllerCondition, ownerCondition;
    const PowerCondition *controllerPolicy =
        publishedPolicy(controller, controllerCondition);
    const PowerCondition *ownerPolicy = nullptr;
    if (owner)
      ownerPolicy = owner == controller
                        ? controllerPolicy
                        : publishedPolicy(owner, ownerCondition);
    std::string name = (Twine("__upf_replay.") + controller.getSymName() + "." +
                        Twine(ordinal))
                           .str();
    auto previous = storage(loc, name + ".normal", builder.getI1Type());
    std::optional<Descriptor> previousOwner;
    if (ownerPolicy && ownerPolicy != controllerPolicy)
      previousOwner = storage(loc, name + ".owner_normal", builder.getI1Type());
    auto contextType = sim::ContextType::get(builder.getContext());
    auto monitor = function(loc, name, {contextType}, sim::EntryKind::Always);
    sim::mark<sim::metadata::PowerMonitor>(monitor);
    auto &entry = monitor.getBody().front();
    auto *evaluate = new Block, *replay = new Block, *wait = new Block;
    monitor.getBody().push_back(evaluate);
    monitor.getBody().push_back(replay);
    monitor.getBody().push_back(wait);
    builder.setInsertionPointToEnd(&entry);
    Value context = entry.getArgument(0);
    Value history = handle(builder, loc, context, previous);
    Value ownerHistory;
    if (previousOwner)
      ownerHistory = handle(builder, loc, context, *previousOwner);
    cf::BranchOp::create(builder, loc, evaluate);
    builder.setInsertionPointToEnd(evaluate);
    Value normal = controllerPolicy->normal(builder, loc, context, false);
    Value wasNormal = load(builder, loc, history);
    store(builder, loc, history, normal);
    Value ownerNormal = normal, ownerWasNormal = wasNormal;
    if (ownerHistory) {
      ownerNormal = ownerPolicy->normal(builder, loc, context, false);
      ownerWasNormal = load(builder, loc, ownerHistory);
      store(builder, loc, ownerHistory, ownerNormal);
    }
    Value one = arith::ConstantIntOp::create(builder, loc, 1, 1);
    Value wasCorrupt = arith::XOrIOp::create(builder, loc, wasNormal, one);
    Value recovery = arith::AndIOp::create(builder, loc, normal, wasCorrupt);
    if (ownerPolicy) {
      Value ownerCorrupt =
          arith::XOrIOp::create(builder, loc, ownerNormal, one);
      Value falling =
          arith::AndIOp::create(builder, loc, ownerWasNormal, ownerCorrupt);
      auto *cancel = new Block, *continueEvaluation = new Block;
      monitor.getBody().push_back(cancel);
      monitor.getBody().push_back(continueEvaluation);
      cf::CondBranchOp::create(builder, loc, falling, cancel,
                               continueEvaluation);
      builder.setInsertionPointToEnd(cancel);
      // IEEE 1801-2018 6.57 does not define the lifetime of a replay still
      // active at the next power loss. Talos applies the scheduled-event
      // cancellation rule in 9.5.3 (upf.txt:14505-14509) to replay children.
      // Original HDL initialization is exempt under 9.2.1 (14131-14136)
      // and runs under the design root, outside this process tree.
      sim::SimDisableChildrenOp::create(builder, loc);
      cf::BranchOp::create(builder, loc, wait);
      builder.setInsertionPointToEnd(continueEvaluation);
      // A separate controller may recover while the target is corrupt.
      // Its replay event has no effect on a domain disabled by 9.5.3.
      if (ownerHistory)
        recovery = arith::AndIOp::create(builder, loc, recovery, ownerNormal);
    }
    // IEEE 1801-2018 6.57 and 9.6.7 (upf.txt:12471-12478,12514-12518,
    // 14647-14650): after the NORMAL publication releases corruption, the
    // monitor queues the fresh activation in Active. Ordinary storage still
    // contains its corrupt value until a process writes it. Isolation
    // remains in effect until its own control releases the port.
    Value now =
        sim::SimTimeNowOp::create(builder, loc, builder.getI64Type(), context);
    Value zero = arith::ConstantIntOp::create(builder, loc, 0, 64);
    Value afterStartup = arith::CmpIOp::create(
        builder, loc, arith::CmpIPredicate::ne, now, zero);
    Value shouldReplay =
        arith::AndIOp::create(builder, loc, recovery, afterStartup);
    cf::CondBranchOp::create(builder, loc, shouldReplay, replay, wait);
    builder.setInsertionPointToEnd(replay);
    for (auto initial : initialBlocks)
      if (failed(replayInitial(builder, loc, context, root, initial)))
        return failure();
    cf::BranchOp::create(builder, loc, wait);
    builder.setInsertionPointToEnd(wait);
    SmallVector<Value> watched;
    std::set<std::tuple<uint64_t, bool, bool>> seen;
    auto watch = [&](Descriptor cell) {
      if (seen.emplace(cell.id, cell.net, cell.driver).second)
        watched.push_back(handle(builder, loc, context, cell));
    };
    auto watchPolicy = [&](const PowerCondition &policy) {
      watch(policy.power);
      if (policy.ground)
        watch(*policy.ground);
      for (auto input : policy.required)
        watch(input);
      for (auto input : policy.policyInputs)
        watch(input);
    };
    watchPolicy(*controllerPolicy);
    if (ownerHistory)
      watchPolicy(*ownerPolicy);
    sim::SimSuspendAnyOp::create(
        builder, loc, watched,
        builder.getDenseI32ArrayAttr(SmallVector<int32_t>(watched.size(), 0)),
        schedule::ContinuationSiteAttr{}, sim::EventRegionAttr{}, evaluate);
    spawnPowerStateMonitor(loc, monitor);
    return success();
  }
  LogicalResult validateSupplySetControls(ArrayRef<upf::UPFSupplySetOp> sets) {
    for (auto set : sets)
      for (auto token : getSupplySetControlReferences(set)) {
        StringRef path = token.getControl().getValue();
        auto found = descriptors.find(path);
        if (found == descriptors.end() ||
            sim::getPackedWidth(found->second.type) != token.getSourceWidth())
          return set.emitError("power-state control is absent or has an "
                               "incompatible width: ")
                 << path;
      }
    return success();
  }
  LogicalResult prepareSupplies(ArrayRef<upf::UPFSupplyOp> roots) {
    if (roots.empty())
      return success();
    if (!root)
      return design.emitError("UPF needs an executable design root");
    llvm::StringSet<> names;
    for (auto supply : roots)
      for (auto name : supply.getNames())
        if (!names.insert(cast<StringAttr>(name).getValue()).second)
          return supply.emitError("ambiguous supply handle name: ") << name;
    for (auto supply : roots) {
      Descriptor d;
      if (auto object = supply.getHdlObjectAttr()) {
        auto found = descriptors.find(object.getValue());
        if (found == descriptors.end() || found->second.net ||
            found->second.driver || !isHDLSupplyType(found->second.type))
          return supply.emitError("implemented supply must bind to a "
                                  "compatible HDL variable: ")
                 << object;
        d = found->second;
        d.hdlSupply = true;
        if (!implementedSupplies.insert(d.id).second)
          return supply.emitError(
                     "HDL supply storage is assigned to distinct roots: ")
                 << object;
      } else {
        d = storage(supply.getLoc(), supply.getSymName(), builder.getI64Type());
      }
      supplies[supply.getSymName()] = d;
      if (supply.getAlwaysOn())
        immutableSupplies.insert(d.id);
      for (auto name : supply.getNames())
        supplyTable.push_back(
            {cast<StringAttr>(name), d, supply.getWritable()});
      // IEEE 1801-2018 9.2.1 initializes supplies before HDL model
      // initialization. Declaration initializers can already read or write a
      // supply (11.2.3.2.6/11.2.3.3.4); initializing only before the first
      // process spawn would sample the wrong value or overwrite such a write.
      builder.setInsertionPointToStart(&root.getBody().front());
      Value ref = handle(builder, supply.getLoc(), root.getArgument(0), d);
      Value initial = arith::ConstantIntOp::create(
          builder, supply.getLoc(), supply.getInitialValue(), 64);
      storeSupplyStorage(builder, supply.getLoc(), ref, d, initial);
    }
    return success();
  }
  LogicalResult
  driveHDLSupplyInputs(ArrayRef<upf::UPFHDLSupplyInputOp> inputs) {
    if (inputs.empty())
      return success();
    SymbolTableCollection symbols;
    llvm::MapVector<FlatSymbolRefAttr, SmallVector<Descriptor>> destinations;
    llvm::StringSet<> ports;
    for (auto input : inputs) {
      if (failed(input.verifySymbolUses(symbols)))
        return failure();
      if (!ports.insert(input.getPort()).second)
        return input.emitOpError(
            "HDL supply input has multiple resolved sources");
      auto target = descriptors.find(input.getPort());
      if (target == descriptors.end() || target->second.net ||
          target->second.driver || !isHDLSupplyType(target->second.type))
        return input.emitOpError("requires a compatible HDL variable input: ")
               << input.getPort();
      Descriptor cell = target->second;
      cell.hdlSupply = true;
      if (!implementedSupplies.insert(cell.id).second)
        return input.emitOpError(
            "HDL supply input is also implemented by another root");
      destinations[input.getSupplyAttr()].push_back(cell);
    }
    for (auto &[symbol, targets] : destinations) {
      auto supply = symbols.lookupNearestSymbolFrom<upf::UPFSupplyOp>(
          inputs.front(), symbol);
      Location loc = supply.getLoc();
      auto source = supplies.lookup(symbol.getValue());
      auto contextType = sim::ContextType::get(builder.getContext());
      auto monitor =
          function(loc, (Twine("__upf_pg_input.") + symbol.getValue()).str(),
                   {contextType}, sim::EntryKind::Always);
      sim::mark<sim::metadata::PowerMonitor>(monitor);
      // IEEE 1801-2018 6.15/9.2.2 (upf.txt:6428-6432,14204-14214): the
      // resolved root is observed once per publication and supplies all
      // compatible HDL input loads in the same simulation step.
      auto &entry = monitor.getBody().front();
      auto *loop = new Block;
      monitor.getBody().push_back(loop);
      builder.setInsertionPointToEnd(&entry);
      Value context = entry.getArgument(0);
      Value root = handle(builder, loc, context, source);
      cf::BranchOp::create(builder, loc, loop);
      builder.setInsertionPointToEnd(loop);
      Value value = loadSupplyStorage(builder, loc, root, source);
      for (auto target : targets) {
        Value endpoint = handle(builder, loc, context, target);
        storeSupplyStorage(builder, loc, endpoint, target, value);
      }
      sim::SimSuspendAnyOp::create(
          builder, loc, ValueRange{root}, builder.getDenseI32ArrayAttr({0}),
          schedule::ContinuationSiteAttr{}, sim::EventRegionAttr{}, loop);
      spawnPowerStateMonitor(loc, monitor);
    }
    return success();
  }
  LogicalResult watch(sim::SimFuncOp fn, Descriptor descriptor) {
    builder.setInsertionPointToStart(&fn.getBody().front());
    Value reference =
        handle(builder, fn.getLoc(), fn.getArgument(0), descriptor);
    SmallVector<Operation *> waits;
    fn.walk([&](Operation *op) {
      if (isa<sim::SimSuspendChangeOp, sim::SimSuspendAnyOp>(op))
        waits.push_back(op);
    });
    for (Operation *op : waits) {
      if (auto any = dyn_cast<sim::SimSuspendAnyOp>(op)) {
        SmallVector<Value> values(any.getWatched());
        values.push_back(reference);
        llvm::append_range(values, any.getContinuationOperands());
        SmallVector<int32_t> edges(any.getEdges());
        edges.push_back(0);
        any.getValuesMutable().assign(values);
        any.setEdgesAttr(builder.getDenseI32ArrayAttr(edges));
      } else {
        auto change = cast<sim::SimSuspendChangeOp>(op);
        builder.setInsertionPoint(op);
        SmallVector<Value> values{change.getWatched(), reference};
        llvm::append_range(values, change.getContinuationOperands());
        sim::SimSuspendAnyOp::create(
            builder, op->getLoc(), values, builder.getDenseI32ArrayAttr({0, 0}),
            change.getSiteAttr(), change.getResumeRegionAttr(),
            change.getContinuation());
        op->erase();
      }
    }
    return success();
  }
  using IsolationSupply =
      std::variant<std::monostate, upf::UPFSupplySetOp, Descriptor>;

  FailureOr<SmallVector<IsolationSupply>>
  isolationSourceSupplies(sim::SimFuncOp fn, upf::UPFDomainOp domain,
                          upf::IsolationStrategyAttr rule) {
    auto refs = rule.getSupplies();
    if (!refs)
      return SmallVector<IsolationSupply>{std::monostate{}};
    SmallVector<IsolationSupply> result;
    if (!refs.empty()) {
      for (auto ref : refs.getAsRange<FlatSymbolRefAttr>()) {
        auto set = SymbolTable::lookupNearestSymbolFrom<upf::UPFSupplySetOp>(
            domain, ref);
        if (!set)
          return domain.emitError("isolation references an unknown supply set");
        result.emplace_back(set);
      }
      return result;
    }
    // IEEE 1801-2018 6.45 and 9.8 (upf.txt:10236-10240,14972-14974):
    // an explicitly empty list uses the location's primary rail. For parent
    // isolation with a binary clamp, ground supplies 0 and power supplies 1.
    if (rule.getLatchClamp())
      return fn.emitError("cannot infer one primary supply rail for a latch clamp");
    auto port = fn.getCodeUnitId()
                    ? portSupplies.portForActor(*fn.getCodeUnitId())
                    : sim::SimPortDeclOp{};
    if (!port)
      return fn.emitError("cannot infer the isolation supply without a port binding");
    auto parent = portSupplies.parentPrimarySupply(port);
    if (failed(parent))
      return failure();
    if (!*parent)
      return fn.emitError("the isolation location has no primary supply set");
    auto primary = SymbolTable::lookupNearestSymbolFrom<upf::UPFSupplySetOp>(
        domain, *parent);
    if (!primary)
      return fn.emitError("the isolation location has no primary supply set");
    auto rail = primary.getFunctions().getAs<FlatSymbolRefAttr>(
        rule.getClamp() == 1 ? "power" : "ground");
    if (!rail)
      return fn.emitError("the isolation location has no primary clamp rail");
    return SmallVector<IsolationSupply>{supplies.lookup(rail.getValue())};
  }

  LogicalResult watchIsolation(sim::SimFuncOp fn,
                               std::optional<Descriptor> control,
                               ArrayRef<IsolationSupply> stages) {
    if (control && failed(watch(fn, *control)))
      return failure();
    if (stages.size() == 1 &&
        std::holds_alternative<std::monostate>(stages.front()))
      return success();
    std::set<std::tuple<uint64_t, bool, bool>> watched;
    if (control)
      watched.emplace(control->id, control->net, control->driver);
    auto watchSupply = [&](Descriptor supply) -> LogicalResult {
      for (auto dependency : supplyInputs(supply))
        if (watched.emplace(dependency.id, dependency.net, dependency.driver)
                .second &&
            failed(watch(fn, dependency)))
          return failure();
      return success();
    };
    for (const auto &stage : stages) {
      if (auto set = std::get_if<upf::UPFSupplySetOp>(&stage)) {
        for (auto ref : getSupplySetReferences(*set))
          if (failed(watchSupply(supplies.lookup(ref.getValue()))))
            return failure();
        for (auto token : getSupplySetControlReferences(*set))
          if (failed(watchSupply(
                  descriptors.lookup(token.getControl().getValue()))))
            return failure();
        if (auto cell = findPowerStateSelection(stateControls, *set);
            cell && failed(watchSupply(*cell)))
          return failure();
      }
      if (auto rail = std::get_if<Descriptor>(&stage))
        if (failed(watchSupply(*rail)))
          return failure();
    }
    return success();
  }

  Value isolateValue(sim::SimFuncOp fn, upf::IsolationStrategyAttr rule,
                     Descriptor control, ArrayRef<IsolationSupply> stages,
                     Operation *before, Value value, unsigned publication = 0) {
    Location loc = before->getLoc();
    Type outputType = value.getType();
    auto logic = cast<sim::LogicType>(sim::getPackedScalarType(outputType));
    SmallVector<Descriptor> latches;
    if (rule.getLatchClamp()) {
      std::string prefix =
          (Twine("__upf_") + fn.getSymName() + ".isolation_latch." +
           Twine(publication)).str();
      for (unsigned index = 0; index < stages.size(); ++index) {
        std::string name =
            stages.size() == 1 ? prefix : prefix + "." + std::to_string(index);
        latches.push_back(storage(loc, name, logic));
      }
    }
    builder.setInsertionPoint(before);
    Value ctx = fn.getArgument(0);
    Value data = flatten(builder, loc, value);
    Value input = load(builder, loc, handle(builder, loc, ctx, control));
    // IEEE 1801-2018 9.8 (upf.txt:14954-14970) uses the previous
    // transparent value while latched. Unknown control corrupts both the
    // output and the saved value. An omitted isolation supply does not
    // introduce a power condition (6.45, upf.txt:10229-10235).
    // With data and control events in the same time slot, the saved value
    // comes from the last transparent evaluation before assertion (6.45,
    // upf.txt:10199). Unordered Active events can race as in an HDL latch
    // (IEEE 1800-2023 4.7, lrm-2023.txt:3851-3859).
    Value active = equalsLevel(builder, loc, input, rule.getHigh());
    Value inactive =
        equalsLevel(builder, loc, input, !rule.getHigh());
    // IEEE 1801-2018 9.8 (upf.txt:14930-14947,14967-14986): each supplied
    // stage qualifies its own output and latch before feeding the next stage.
    for (auto [index, stage] : llvm::enumerate(stages)) {
      Value powered;
      if (auto set = std::get_if<upf::UPFSupplySetOp>(&stage)) {
        Value selected =
            readPowerStateSelection(builder, loc, ctx, stateControls, *set);
        powered =
            evaluateSupplySet(
                *set, builder, loc, ctx, descriptors,
                [&](FlatSymbolRefAttr ref) {
                  return readSupply(loc, ctx, supplies.lookup(ref.getValue()));
                },
                nullptr, selected)
                .normal;
      }
      if (auto rail = std::get_if<Descriptor>(&stage)) {
        constexpr int32_t fullOn = 1;
        Value state = interpretedSupplyState(
            builder, loc, readSupply(loc, ctx, *rail), std::nullopt);
        powered = arith::CmpIOp::create(
            builder, loc, arith::CmpIPredicate::eq, state,
            arith::ConstantIntOp::create(builder, loc, fullOn, 32));
      }
      Value stageActive = active, stageInactive = inactive;
      if (powered) {
        stageActive = arith::AndIOp::create(builder, loc, powered, active);
        stageInactive = arith::AndIOp::create(builder, loc, powered, inactive);
      }
      Value transparent = logicSelect(builder, loc, stageInactive, data,
                                      corrupt(builder, loc, logic));
      Value latchRef;
      if (!latches.empty())
        latchRef = handle(builder, loc, ctx, latches[index]);
      Value clamp = latchRef
                        ? load(builder, loc, latchRef)
                        : logicConstant(builder, loc, logic, rule.getClamp());
      data = logicSelect(builder, loc, stageActive, clamp, transparent);
      if (latchRef)
        store(builder, loc, latchRef, data);
    }
    if (data.getType() != outputType)
      data = sim::SimPackedUnflattenOp::create(builder, loc, outputType, data);
    return data;
  }
  FailureOr<upf::UPFPortValueOp> checkedOutput(sim::SimFuncOp fn,
                                              unsigned portWidth,
                                              StringRef strategy) {
    if (!fn.getCodeUnitId() ||
        !portSupplies.publicationIsProven(*fn.getCodeUnitId()))
      return fn.emitError(llvm::Twine(strategy) +
                          " requires a marked value from its exact logical "
                          "port source view");
    SmallVector<upf::UPFPortValueOp> values;
    fn.walk([&](upf::UPFPortValueOp value) { values.push_back(value); });
    if (values.size() != 1 || !fn.getCodeUnitId() ||
        values.front().getActor() != *fn.getCodeUnitId() ||
        sim::getPackedWidth(values.front().getType()) != portWidth)
      return fn.emitError(
          llvm::Twine(strategy) +
          " requires one exact logical port publication value");
    auto marker = values.front();
    unsigned publications = 0;
    bool invalid = false;
    size_t work = 0;
    auto dependsOnPort = [&](Value value) {
      SmallVector<Value> pending{value};
      llvm::DenseSet<Value> seen;
      while (!pending.empty()) {
        if (++work > 1048576)
          return false;
        Value next = pending.pop_back_val();
        if (next == marker.getResult())
          return true;
        if (!seen.insert(next).second)
          continue;
        auto *definition = next.getDefiningOp();
        if (definition && isMemoryEffectFree(definition))
          llvm::append_range(pending, definition->getOperands());
      }
      return false;
    };
    fn.walk([&](Operation *op) {
      if (op == fn.getOperation() || isa<upf::UPFPortValueOp>(op))
        return;
      Value value;
      if (auto drive = dyn_cast<sim::SimDriverDriveOp>(op))
        value = drive.getValue();
      if (auto store = dyn_cast<sim::SimRefStoreOp>(op))
        value = store.getValue();
      if (auto write = dyn_cast<sim::SimNetWriteOp>(op))
        value = write.getValue();
      if (value) {
        ++publications;
        invalid |= !dependsOnPort(value) ||
                   sim::getPackedWidth(value.getType()) != portWidth;
        return;
      }
      // A new isolation sensitivity must not rerun side effects of an
      // actual lvalue expression. Such actors need a publication view with
      // a separately frozen target, rather than a body-wide write rewrite.
      if (isa<sim::SimRefLoadOp, sim::SimNetReadOp, sim::SimSuspendChangeOp,
              sim::SimSuspendAnyOp, sim::SimEventSnapshotFlushOp>(op) ||
          isMemoryEffectFree(op))
        return;
      invalid = true;
    });
    if (invalid || publications != 1)
      return fn.emitError(
          llvm::Twine(strategy) +
          " of side-effectful or split output connections requires "
          "publication views and is not implemented");
    auto outputType = marker.getInput().getType();
    auto logic = dyn_cast_or_null<sim::LogicType>(
        sim::getPackedScalarType(outputType));
    if (!logic || !supportedState(outputType))
      return marker.emitError(
          llvm::Twine("UPF ") + strategy + " requires four-state packed outputs");
    return marker;
  }

  LogicalResult repeatOutput(sim::SimFuncOp fn, upf::UPFDomainOp domain,
                             upf::RepeaterStrategyAttr rule,
                             unsigned portWidth) {
    auto source = SymbolTable::lookupNearestSymbolFrom<upf::UPFSupplySetOp>(
        domain, rule.getSupply());
    if (!source)
      return domain.emitError("repeater references an unknown supply set");
    auto output = checkedOutput(fn, portWidth, "repeater");
    if (failed(output))
      return failure();
    SmallVector<IsolationSupply> stages{source};
    if (failed(watchIsolation(fn, std::nullopt, stages)))
      return failure();

    // IEEE 1801-2018 9.10 (upf.txt:15016-15028): publish the original
    // value while the repeater supply is NORMAL and the corrupt value
    // otherwise. Changes to that supply wake the same publication actor.
    auto marker = *output;
    builder.setInsertionPoint(marker);
    Location loc = marker.getLoc();
    Value context = fn.getArgument(0);
    auto read = [&](FlatSymbolRefAttr reference) {
      return readSupply(loc, context, supplies.lookup(reference.getValue()));
    };
    Value selected =
        readPowerStateSelection(builder, loc, context, stateControls, source);
    auto policy = evaluateSupplySet(source, builder, loc, context, descriptors,
                                    read, nullptr, selected);
    Value original = marker.getInput();
    Value flat = flatten(builder, loc, original);
    Value unknown = corrupt(builder, loc, flat.getType());
    Value result = logicSelect(builder, loc, policy.normal, flat, unknown);
    if (result.getType() != original.getType())
      result = sim::SimPackedUnflattenOp::create(builder, loc, original.getType(),
                                                   result);
    marker.getInputMutable().assign(result);
    return success();
  }

  LogicalResult isolation(sim::SimFuncOp fn, upf::UPFDomainOp domain,
                          upf::IsolationStrategyAttr rule, Descriptor control,
                          std::optional<unsigned> portWidth = {}) {
    auto stages = isolationSourceSupplies(fn, domain, rule);
    if (failed(stages))
      return failure();
    if (portWidth) {
      auto output = checkedOutput(fn, *portWidth, "isolation");
      if (failed(output))
        return failure();
      if (failed(watchIsolation(fn, control, *stages)))
        return failure();
      auto marker = *output;
      marker.getInputMutable().assign(
          isolateValue(fn, rule, control, *stages, marker, marker.getInput()));
      return success();
    }
    if (failed(watchIsolation(fn, control, *stages)))
      return failure();
    SmallVector<Operation *> writes;
    fn.walk([&](Operation *op) {
      if (isa<sim::SimDriverDriveOp, sim::SimRefStoreOp, sim::SimNetWriteOp>(
              op))
        writes.push_back(op);
    });
    if (writes.empty())
      return fn.emitError(
          "UPF isolation requires an explicit scalar output connection");
    for (auto [publication, op] : llvm::enumerate(writes)) {
      Value value;
      if (auto drive = dyn_cast<sim::SimDriverDriveOp>(op))
        value = drive.getValue();
      if (auto write = dyn_cast<sim::SimRefStoreOp>(op))
        value = write.getValue();
      if (auto write = dyn_cast<sim::SimNetWriteOp>(op))
        value = write.getValue();
      Type outputType = value.getType();
      if (portWidth && sim::getPackedWidth(outputType) != *portWidth)
        return op->emitError("isolation connection actor requires an exact "
                             "logical port write view");
      auto logic = dyn_cast_or_null<sim::LogicType>(
          sim::getPackedScalarType(outputType));
      if (!logic || !supportedState(outputType))
        return op->emitError(
            "initial UPF isolation requires four-state packed outputs");
      Value result =
          isolateValue(fn, rule, control, *stages, op, value, publication);
      if (auto drive = dyn_cast<sim::SimDriverDriveOp>(op))
        drive.getValueMutable().assign(result);
      if (auto write = dyn_cast<sim::SimRefStoreOp>(op))
        write.getValueMutable().assign(result);
      if (auto write = dyn_cast<sim::SimNetWriteOp>(op))
        write.getValueMutable().assign(result);
    }
    return success();
  }
  LogicalResult gate(sim::SimFuncOp fn, const PowerCondition &condition,
                     Descriptor restoration, Descriptor epoch,
                     bool qualifyClock, bool inlineOutput = true) {
    SmallVector<Operation *> waits;
    fn.walk([&](Operation *op) {
      if (op->getName().getStringRef().starts_with("simulation.suspend."))
        waits.push_back(op);
    });
    if (waits.empty() && levelProcess(fn.getEntryKind())) {
      // IEEE 1801-2018 9.6.7: even a constant expression must reevaluate on
      // restoration. Keep its original body behind the guard, and replace
      // returns with a power-control wait. Never branch into the region entry.
      Block &entry = fn.getBody().front();
      Block *body = entry.splitBlock(entry.begin());
      Block *activation = new Block, *wait = new Block;
      fn.getBody().push_back(activation);
      fn.getBody().push_back(wait);
      SmallVector<sim::SimReturnOp> returns;
      fn.walk([&](sim::SimReturnOp op) { returns.push_back(op); });
      for (auto op : returns) {
        builder.setInsertionPoint(op);
        cf::BranchOp::create(builder, op.getLoc(), wait);
        op.erase();
      }
      builder.setInsertionPointToEnd(&entry);
      Value watched =
          handle(builder, fn.getLoc(), fn.getArgument(0), restoration);
      cf::BranchOp::create(builder, fn.getLoc(), activation);
      builder.setInsertionPointToEnd(activation);
      Value on = condition.normal(builder, fn.getLoc(), fn.getArgument(0));
      on = arith::AndIOp::create(builder, fn.getLoc(), on,
                                 load(builder, fn.getLoc(), watched));
      cf::CondBranchOp::create(builder, fn.getLoc(), on, body, wait);
      builder.setInsertionPointToEnd(wait);
      sim::SimSuspendChangeOp::create(
          builder, fn.getLoc(), watched, ValueRange{},
          schedule::ContinuationSiteAttr{}, sim::EventRegionAttr{}, activation);
      return success();
    }
    if (waits.size() != 1)
      return fn.emitError("initial UPF domain requires one repeating event "
                          "control per process");
    Operation *wait = waits.front();
    if (!isa<sim::SimSuspendChangeOp, sim::SimSuspendAnyOp,
             sim::SimSuspendEdgeOp, sim::SimSuspendEdgeIffOp>(wait))
      return wait->emitError(
          "blocking timing inside a switchable domain is not implemented");
    // IEEE 1801-2018 9.5.3/9.6.2 suppress the complete activation, including
    // branches preceding the wait. The wait's continuation is the activation
    // entry for both explicit event controls and implicit combinational loops.
    Block *skip;
    Block *gate = wait->getSuccessor(0);
    bool leadingWait = wait->hasAttr("schedule.repeating_always_wait") ||
                       wait->hasAttr("schedule.top_level_wildcard_wait");
    if (leadingWait) {
      skip = wait->getBlock();
    } else {
      if (!levelProcess(fn.getEntryKind()))
        return fn.emitError("UPF requires a top-level repeating event control");
      Block *last = wait->getBlock();
      skip = last->splitBlock(Block::iterator(wait));
      builder.setInsertionPointToEnd(last);
      cf::BranchOp::create(builder, fn.getLoc(), skip);
    }
    if (skip->getNumArguments() != 0 || gate == &fn.getBody().front())
      return fn.emitError("initial UPF process requires an explicit repeating "
                          "sensitivity loop");
    // IEEE 1801-2018 9.6.7: restoration reevaluates combinational/level logic,
    // but must not invent an edge activation for edge-sensitive state.
    bool edgeSensitive =
        isa<sim::SimSuspendEdgeOp, sim::SimSuspendEdgeIffOp>(wait);
    if (auto any = dyn_cast<sim::SimSuspendAnyOp>(wait)) {
      bool level = llvm::any_of(any.getEdges(), sim::isChangeWait);
      bool edge = llvm::any_of(any.getEdges(), [](int32_t kind) {
        return !sim::isChangeWait(kind);
      });
      if (edge && level)
        return fn.emitError("mixed level/edge sensitivity in a switchable "
                            "domain is not implemented");
      edgeSensitive = edge;
    }
    std::optional<FrozenClock> frozen;
    if (edgeSensitive && qualifyClock) {
      auto clock = clocks->freeze(
          fn, "__upf_clock." + std::to_string(fn.getCodeUnitId().value_or(0)),
          epoch, [&](OpBuilder &b, Location loc, Value ctx) {
            return condition.normal(b, loc, ctx, false);
          });
      if (failed(clock))
        return failure();
      frozen = *clock;
    }
    Block *body = gate->splitBlock(gate->begin());
    builder.setInsertionPointToEnd(gate);
    Value ctx = fn.getArgument(0);
    Value on;
    if (frozen) {
      on = arith::AndIOp::create(
          builder, fn.getLoc(),
          load(builder, fn.getLoc(),
               handle(builder, fn.getLoc(), ctx, frozen->valid)),
          arith::CmpIOp::create(
              builder, fn.getLoc(), arith::CmpIPredicate::eq,
              load(builder, fn.getLoc(),
                   handle(builder, fn.getLoc(), ctx, frozen->epoch)),
              load(builder, fn.getLoc(),
                   handle(builder, fn.getLoc(), ctx, epoch))));
    } else {
      on = condition.normal(builder, fn.getLoc(), ctx, inlineOutput);
    }
    if (!edgeSensitive) {
      // IEEE 1801-2018 9.2.1/9.6.7: control-net routing can settle after the
      // root's initial aggregate snapshot. Wait for publication before the
      // first level activation, avoiding a second startup "restoration" run.
      Value published =
          load(builder, fn.getLoc(),
               handle(builder, fn.getLoc(), fn.getArgument(0), restoration));
      on = arith::AndIOp::create(builder, fn.getLoc(), on, published);
    }
    cf::CondBranchOp::create(builder, fn.getLoc(), on, body, ValueRange{}, skip,
                             ValueRange{});
    // Only aggregate power transitions wake level logic. A raw control can
    // change while the domain remains NORMAL without activating HDL code.
    return edgeSensitive ? success() : watch(fn, restoration);
  }
  LogicalResult exactLoss(const PowerCondition &condition, StringRef prefix,
                          Descriptor epoch, Descriptor restoration,
                          ArrayRef<Descriptor> ordinary) {
    Location loc = root.getLoc();
    llvm::DenseSet<uint64_t> owned;
    for (auto target : ordinary)
      owned.insert(target.id);
    WalkResult overrides =
        owned.empty() ? WalkResult::advance() : design.walk([&](Operation *op) {
          Value target;
          if (auto force = dyn_cast<sim::SimOverrideOp>(op))
            target = force.getTarget();
          if (auto force = dyn_cast<sim::SimDynamicOverrideOp>(op))
            target = force.getTarget();
          if (auto release = dyn_cast<sim::SimReleaseOverrideOp>(op))
            target = release.getTarget();
          if (!target || !isa<sim::RefType>(target.getType()))
            return WalkResult::advance();
          auto fn = op->getParentOfType<sim::SimFuncOp>();
          auto id = storageID(target, fn);
          if (!id) {
            if (!nbaWindows)
              nbaWindows = std::make_unique<ReferenceWindows>(design);
            auto resolved = nbaWindows->getRoot(target);
            if (failed(resolved))
              return WalkResult::interrupt();
            id = resolved->id;
          }
          if (!owned.contains(*id))
            return WalkResult::advance();
          op->emitError(
              "force, procedural assign and release on exact power-loss "
              "storage are not implemented");
          return WalkResult::interrupt();
        });
    if (overrides.wasInterrupted())
      return failure();
    SmallVector<SmallVector<Descriptor>> groups{{epoch, restoration}};
    uint64_t width = 65;
    for (auto target : ordinary) {
      uint64_t bits = *sim::getPackedWidth(target.type);
      if (bits > llvm::IntegerType::MAX_INT_BITS)
        return emitError(loc)
               << "domain loss target exceeds supported packed width";
      if (bits > llvm::IntegerType::MAX_INT_BITS - width) {
        groups.emplace_back();
        width = 0;
      }
      groups.back().push_back(target);
      width += bits;
    }
    for (auto group : llvm::enumerate(groups)) {
      size_t index = group.index();
      auto &targets = group.value();
      std::string name = (prefix + ".loss." + Twine(index)).str();
      auto callback = [&](StringRef suffix,
                          llvm::function_ref<Value(Value)> body)
          -> FailureOr<PublicationCallback> {
        auto fn = function(loc, name + suffix.str(),
                           {sim::ContextType::get(builder.getContext())},
                           sim::EntryKind::Observer);
        sim::mark<sim::metadata::PowerMonitor>(fn);
        builder.setInsertionPointToEnd(&fn.getBody().front());
        Value result = body(fn.getArgument(0));
        fn.setFunctionType(
            builder.getFunctionType(fn.getArgumentTypes(), {result.getType()}));
        schedule::set<schedule::Field::ObserverWidth>(
            fn,
            builder.getI32IntegerAttr(*sim::getPackedWidth(result.getType())));
        schedule::set<schedule::Field::ObserverFourState>(
            fn, builder.getBoolAttr(isa<sim::LogicType>(result.getType())));
        sim::SimReturnOp::create(builder, loc, result);
        return closePublicationCallback(fn, builder);
      };
      auto primary = callback(".power", [&](Value ctx) {
        return condition.normal(builder, loc, ctx, false);
      });
      auto value = [&](Value ctx, Descriptor target) -> Value {
        if (target.id == epoch.id)
          return arith::AddIOp::create(
              builder, loc,
              load(builder, loc, handle(builder, loc, ctx, epoch)),
              arith::ConstantIntOp::create(builder, loc, 1, 64));
        if (target.id == restoration.id)
          return arith::ConstantIntOp::create(builder, loc, 0, 1);
        return corrupt(builder, loc, target.type);
      };
      auto sampler = callback(".capture", [&](Value ctx) -> Value {
        SmallVector<Value> parts;
        uint64_t bits = 0;
        for (auto target : llvm::reverse(targets)) {
          Value part = flatten(builder, loc, value(ctx, target));
          unsigned partWidth = *sim::getPackedWidth(part.getType());
          if (isa<IntegerType>(part.getType()))
            part = sim::SimLogicFromBitsOp::create(
                builder, loc,
                sim::LogicType::get(builder.getContext(), partWidth), part);
          parts.push_back(part);
          bits += partWidth;
        }
        return parts.size() == 1
                   ? parts.front()
                   : sim::SimLogicConcatOp::create(
                         builder, loc,
                         sim::LogicType::get(builder.getContext(), bits),
                         parts);
      });
      if (failed(primary) || failed(sampler))
        return failure();
      auto initializer = function(loc, name + ".initialize",
                                  {sim::ContextType::get(builder.getContext())},
                                  sim::EntryKind::Function);
      sim::mark<sim::metadata::PowerMonitor>(initializer);
      Block *off = new Block, *done = new Block;
      initializer.getBody().push_back(off);
      initializer.getBody().push_back(done);
      builder.setInsertionPointToEnd(&initializer.getBody().front());
      Value ctx = initializer.getArgument(0);
      cf::CondBranchOp::create(
          builder, loc, condition.normal(builder, loc, ctx, false), done, off);
      builder.setInsertionPointToEnd(off);
      SmallVector<int32_t> cancel;
      for (auto [at, target] : llvm::enumerate(targets)) {
        Value reference = handle(builder, loc, ctx, target);
        if (target.id != epoch.id && target.id != restoration.id) {
          cancel.push_back(at);
          sim::SimPowerCancelNBAOp::create(builder, loc, ctx, reference,
                                           *sim::getPackedWidth(target.type));
        }
        store(builder, loc, reference, value(ctx, target));
      }
      cf::BranchOp::create(builder, loc, done);
      builder.setInsertionPointToEnd(done);
      sim::SimReturnOp::create(builder, loc, ValueRange{});
      auto owner = function(loc, name + ".owner",
                            {sim::ContextType::get(builder.getContext())},
                            sim::EntryKind::Fork);
      sim::mark<sim::metadata::PowerMonitor>(owner);
      schedule::set<schedule::Field::DetachedControls>(owner,
                                                       builder.getUnitAttr());
      schedule::set<schedule::Field::PrimeOnSpawn>(owner,
                                                   builder.getUnitAttr());
      builder.setInsertionPointToEnd(&owner.getBody().front());
      ctx = owner.getArgument(0);
      sim::SimCallOp::create(builder, loc, TypeRange{},
                             initializer.getSymNameAttr(), ValueRange{ctx},
                             ArrayAttr{}, ArrayAttr{});
      Value initial = sim::SimCallOp::create(
                          builder, loc, primary->function.getResultTypes(),
                          primary->function.getSymNameAttr(),
                          publicationArguments(builder, loc, ctx, *primary),
                          ArrayAttr{}, ArrayAttr{})
                          .getResult(0);
      SmallVector<Value> values{
          bindPublication(builder, loc, ctx, *primary, true), initial,
          bindPublication(builder, loc, ctx, *sampler, false)};
      for (auto target : targets)
        values.push_back(handle(builder, loc, ctx, target));
      sim::SimEventSnapshotRegisterOp::create(
          builder, loc, ctx, values, targets.size(), 0,
          builder.getDenseI32ArrayAttr(
              {static_cast<int32_t>(sim::EdgeKind::Negedge)}),
          builder.getDenseI32ArrayAttr({-1}),
          builder.getDenseI32ArrayAttr(cancel));
      auto *park = new Block;
      owner.getBody().push_back(park);
      sim::SimSuspendForeverOp::create(builder, loc, ValueRange{},
                                       schedule::ContinuationSiteAttr{},
                                       sim::EventRegionAttr{}, park);
      builder.setInsertionPointToEnd(park);
      sim::SimReturnOp::create(builder, loc, ValueRange{});
      auto spawn = llvm::find_if(root.getBody().front(), [](Operation &op) {
        return isa<sim::SimSpawnOp>(op);
      });
      builder.setInsertionPoint(spawn == root.getBody().front().end()
                                    ? root.getBody().front().getTerminator()
                                    : &*spawn);
      sim::SimSpawnOp::create(builder, loc, owner.getSymNameAttr(),
                              ValueRange{root.getArgument(0)}, ArrayAttr{},
                              ArrayAttr{});
    }
    return success();
  }
  void reportSwitchConflict(upf::UPFDomainOp domain,
                            const PowerCondition &condition, Value context) {
    if (condition.off.nodes.empty())
      return;
    Location loc = domain.getLoc();
    Value conflict = condition.conflict(builder, loc, context);
    Region *body = builder.getInsertionBlock()->getParent();
    Block *report = new Block, *evaluate = new Block;
    body->push_back(report);
    body->push_back(evaluate);
    cf::CondBranchOp::create(builder, loc, conflict, report, evaluate);
    builder.setInsertionPointToEnd(report);
    sim::SimErrorOp::create(builder, loc, context);
    Value descriptor =
        arith::ConstantIntOp::create(builder, loc, 0x80000002u, 32);
    Value message = sim::SimBytesConstantOp::create(
        builder, loc,
        "UPF domain " + domain.getSymName().str() +
            ": ON/PARTIAL and OFF conditions are simultaneously true (IEEE "
            "1801-2018 6.22)");
    sim::SimDisplayOp::create(builder, loc, context, descriptor,
                              ValueRange{message}, true, sim::Radix::Decimal,
                              builder.getDenseI32ArrayAttr({0}), StringAttr{},
                              StringAttr{}, IntegerAttr{}, IntegerAttr{});
    cf::BranchOp::create(builder, loc, evaluate);
    builder.setInsertionPointToEnd(evaluate);
  }

  void switchOnly(upf::UPFDomainOp domain, const PowerCondition &condition) {
    Location loc = domain.getLoc();
    auto monitor = function(
        loc, "__upf_" + domain.getSymName().str() + ".switch",
        {sim::ContextType::get(builder.getContext())}, sim::EntryKind::Always);
    sim::mark<sim::metadata::PowerMonitor>(monitor);
    Block &entry = monitor.getBody().front();
    Block *loop = new Block, *wait = new Block;
    monitor.getBody().push_back(loop);
    monitor.getBody().push_back(wait);
    builder.setInsertionPointToEnd(&entry);
    Value context = entry.getArgument(0);
    SmallVector<Value> watched;
    std::set<std::tuple<uint64_t, bool, bool>> seen;
    auto watch = [&](Descriptor descriptor) {
      if (seen.emplace(descriptor.id, descriptor.net, descriptor.driver).second)
        watched.push_back(handle(builder, loc, context, descriptor));
    };
    for (StringRef path : condition.controls)
      watch(descriptors.lookup(path));
    SmallVector<Descriptor> inputs;
    condition.gatherInputs(inputs);
    for (auto input : inputs)
      watch(input);
    cf::BranchOp::create(builder, loc, loop);
    builder.setInsertionPointToEnd(loop);
    // 6.20 permits an empty extent. The abstract switch remains a real supply
    // driver (6.22/9.2.2), independent of whether any RTL needs corruption.
    Value output = handle(builder, loc, context, condition.power);
    Value supply = condition.drivenSupply(builder, loc, context);
    storeSupplyStorage(builder, loc, output, condition.power, supply);
    reportSwitchConflict(domain, condition, context);
    cf::BranchOp::create(builder, loc, wait);
    builder.setInsertionPointToEnd(wait);
    sim::SimSuspendAnyOp::create(
        builder, loc, watched,
        builder.getDenseI32ArrayAttr(SmallVector<int32_t>(watched.size(), 0)),
        schedule::ContinuationSiteAttr{}, sim::EventRegionAttr{}, loop);
    Operation *firstSpawn = nullptr;
    for (Operation &op : root.getBody().front())
      if (isa<sim::SimSpawnOp>(op)) {
        firstSpawn = &op;
        break;
      }
    builder.setInsertionPoint(
        firstSpawn ? firstSpawn : root.getBody().front().getTerminator());
    sim::SimSpawnOp::create(builder, loc, monitor.getSymNameAttr(),
                            ValueRange{root.getArgument(0)}, ArrayAttr{},
                            ArrayAttr{});
  }

  LogicalResult apply(upf::UPFDomainOp domain) {
    if (!root)
      return domain.emitError("UPF needs an executable design root");
    std::optional<PowerCondition> localCondition;
    auto planned = computed.find(supplies.lookup(domain.getPower()).id);
    if (domain.getInputAttr() && planned == computed.end())
      return domain.emitError("no planned source for power-switch output");
    PowerCondition &condition =
        domain.getInputAttr() ? *planned->second
                              : localCondition.emplace(domain, descriptors,
                                                       supplies, stateControls);
    // Borrow the supplying switch's evaluation without making the anonymous
    // owner a second driver. Published observations remain published; inline
    // callers use the same source controls/voltage as the physical parent.
    if (domain.getAnonymousParentAttr())
      if (auto source = computed.find(condition.power.id);
          source != computed.end()) {
        condition.inherited = source->second.get();
        condition.controls = source->second->controls;
      }
    if (auto acknowledgments = domain.getAcknowledgmentsAttr();
        acknowledgments && !acknowledgments.empty()) {
      auto power = SymbolTable::lookupNearestSymbolFrom<upf::UPFSupplySetOp>(
          domain, domain.getSwitchSupplyAttr());
      if (!power)
        return domain.emitError("acknowledgment supply set is missing");
      for (auto ack :
           acknowledgments.getAsRange<upf::SwitchAcknowledgmentAttr>())
        if (failed(lowerAcknowledgment(domain, condition, power, ack)))
          return failure();
    }
    const auto &controls = condition.controls;
    for (StringRef path : controls) {
      auto found = descriptors.find(path);
      if (found == descriptors.end())
        return domain.emitError(
                   "power control is absent from the simulation design: ")
               << path;
      if (!supportedState(found->second.type))
        return domain.emitError("power control must be packed integral: ")
               << path;
      if (contains(domain, path))
        return domain.emitError(
                   "power control must be outside the switchable domain: ")
               << path;
    }
    for (auto token : condition.references)
      if (sim::getPackedWidth(
              descriptors.lookup(token.getControl().getValue()).type) !=
          token.getSourceWidth())
        return domain.emitError("power control source width disagrees with "
                                "simulation storage: ")
               << token.getControl().getValue();
    if (domain.getExtentAttr().getIncluded().empty()) {
      if (condition.input)
        switchOnly(domain, condition);
      domain.erase();
      return success();
    }
    llvm::DenseSet<uint64_t> computedInputs;
    for (auto unit : design.getOps<sim::SimCodeUnitDeclOp>())
      if (sim::has<sim::metadata::ComputedPortInput>(unit) &&
          contains(domain, scopePaths.lookup(unit.getScopeId())))
        computedInputs.insert(unit.getId());
    SmallVector<StringRef> boundaries = boundaryInstances(domain);
    // IEEE 1801-2018 6.45 applies isolation only on the domain interface.
    // Multiple boundary instances can exchange internal same-domain traffic;
    // even diff_supply_only FALSE needs that interface/path classification.
    // A whole-output mux cannot yet represent these multiple-boundary paths.
    auto isolationRules = isolationStrategies(domain);
    bool usesIsolation = upf_detail::hasIsolation(domain);
    bool usesRepeaters = bool(domain.getRepeaterStrategiesAttr());
    if (usesIsolation &&
        (boundaries.size() != 1 ||
         !domain.getExtentAttr().getExcluded().empty()))
      return domain.emitError(
          "isolation across multiple boundary instances "
          "requires per-path handling and is not implemented");
    if (usesRepeaters &&
        (boundaries.size() != 1 || !domain.getExtentAttr().getExcluded().empty()))
      return domain.emitError(
          "repeaters across multiple boundary instances require per-path handling");
    llvm::DenseSet<uint64_t> boundaryScopes;
    for (auto scope : design.getOps<sim::SimScopeDeclOp>()) {
      auto path = scope.getHierarchicalName();
      if (path && scope.getDefinitionName() &&
          llvm::is_contained(boundaries, *path))
        boundaryScopes.insert(scope.getId());
    }
    if (boundaryScopes.size() != boundaries.size())
      return domain.emitError(
          "power-domain element has no simulation instance scope");
    bool bindingIsolation =
        (usesIsolation || usesRepeaters) && portSupplies.usesBindings();
    if (usesRepeaters && !bindingIsolation)
      return domain.emitError("repeater strategies require reflected port bindings");
    if (bindingIsolation &&
        failed(portSupplies.checkIsolationOutputs(domain, boundaries)))
      return failure();
    llvm::DenseMap<uint64_t, upf::IsolationStrategyAttr> isolatedPorts;
    llvm::DenseMap<uint64_t, upf::RepeaterStrategyAttr> repeatedPorts;
    // Reflected declarations survive net merging. Even when every
    // candidate excludes isolation, the port still needs a unique winner.
    if (bindingIsolation || domain.getIsolationStrategiesAttr())
      for (auto port : design.getOps<sim::SimPortDeclOp>())
        if (boundaryScopes.contains(port.getScopeId()) &&
            port.getDirection() == sim::PortDirection::Output) {
          auto applies = [&](upf::IsolationStrategyAttr policy) {
            return portSupplies.isolate(domain, port, policy);
          };
          std::string instance = scopePaths.lookup(port.getScopeId());
          auto selection = selectIsolation(domain, isolationRules, instance,
                                          port.getHierarchicalName(), applies);
          if (failed(selection))
            return failure();
          if (*selection)
            isolatedPorts.try_emplace(port.getId(), *selection);
          auto repeater = selectRepeater(domain, instance,
                                         port.getHierarchicalName());
          if (failed(repeater))
            return failure();
          if (*repeater) {
            if (*selection)
              return port.emitError(
                  "ordering isolation and a repeater on one path is not implemented");
            repeatedPorts.try_emplace(port.getId(), *repeater);
          }
        }
    bool hasIsolation = usesIsolation &&
                        (!bindingIsolation || !isolatedPorts.empty());
    bool hasOutputPolicy = hasIsolation || !repeatedPorts.empty();
    SmallVector<sim::SimFuncOp> processes, outputs;
    for (auto fn : design.getOps<sim::SimFuncOp>()) {
      if (!fn.getCodeUnitId() ||
          !contains(domain, unitPaths.lookup(*fn.getCodeUnitId())))
        continue;
      switch (fn.getEntryKind()) {
      case sim::EntryKind::Always:
      case sim::EntryKind::AlwaysFF:
      case sim::EntryKind::AlwaysComb:
      case sim::EntryKind::AlwaysLatch:
      case sim::EntryKind::Continuous:
        processes.push_back(fn);
        break;
      case sim::EntryKind::PortOutput:
        // The immutable connection identity names its CHILD instance. Its
        // code-unit scope ID is the parent and cannot select this boundary.
        // IEEE 1801-2018 6.20/6.45 and 8.3.3(g),(j): leave internal
        // same-domain module connections transparent.
        if (bindingIsolation) {
          if (!hasOutputPolicy)
            break;
          auto port = portSupplies.portForActor(*fn.getCodeUnitId());
          if (!port)
            return fn.emitError("isolation requires a port binding for this "
                                "actor");
          if (isolatedPorts.contains(port.getId()) ||
              repeatedPorts.contains(port.getId()))
            outputs.push_back(fn);
        } else if (llvm::is_contained(
                       boundaries,
                       StringRef(unitPaths.lookup(*fn.getCodeUnitId()))
                           .rsplit('.')
                           .first))
          outputs.push_back(fn);
        break;
      case sim::EntryKind::PortInput:
      case sim::EntryKind::PortInitialize:
        if (computedInputs.contains(*fn.getCodeUnitId())) {
          // The restored constant actor is no longer a one-time initializer.
          // Keep executable and inventory kinds equal; steady-state analyses
          // use this distinction independently of the actor's new CFG.
          fn.setEntryKind(sim::EntryKind::PortInput);
          units.lookup(*fn.getCodeUnitId())
              .setCodeUnitKind(sim::EntryKind::PortInput);
          processes.push_back(fn);
        }
        break;
      case sim::EntryKind::Observer:
        break;
      case sim::EntryKind::Initial:
        break; // IEEE 1801 9.2.1: model initialization is unaffected.
      case sim::EntryKind::Function:
        // Direct helper execution inherits its procedural caller's power and
        // initialization context; ordinary writes are handled globally below.
        break;
      default:
        return fn.emitError(
            "initial UPF slice supports event-controlled RTL and combinational "
            "processes; this code-unit kind is not implemented");
      }
    }
    llvm::DenseSet<uint64_t> inputStorage, computedStorage;
    for (auto port : design.getOps<sim::SimPortDeclOp>()) {
      if (!contains(domain, port.getHierarchicalName()))
        continue;
      if (port.getDirection() == sim::PortDirection::InOut)
        return port.emitError(
            "inout ports in a switchable domain are not implemented");
      if (port.getDirection() == sim::PortDirection::Input &&
          !port.getSourceIsNet()) {
        inputStorage.insert(port.getSourceId());
        std::string connection = scopePaths.lookup(port.getScopeId()) +
                                 ".$port_connection_" +
                                 std::to_string(port.getOrdinal());
        auto found = unitIDs.find(connection);
        if (found != unitIDs.end() && computedInputs.contains(found->second))
          computedStorage.insert(port.getSourceId());
      }
      if (usesIsolation && !bindingIsolation &&
          boundaryScopes.contains(port.getScopeId()) &&
          port.getDirection() == sim::PortDirection::Output &&
          port.getSourceIsNet())
        return port.emitError(
            "isolation of a net output requires an explicit port binding");
    }
    for (uint64_t id : computedStorage)
      inputStorage.erase(id);
    SmallVector<Descriptor> targets;
    llvm::DenseSet<uint64_t> continuouslyDriven, ownedDrivers;
    for (auto process : processes) {
      // IEEE 1801-2018 9.5.3/9.6.2 corrupt contributions of powered logic,
      // not every driver of an aliased net. Descendant input ports can name
      // nets driven inside this domain; their port status must not exempt
      // those contributions. Port routing processes stay transparent.
      for (auto [index, argument] : llvm::enumerate(process.getArguments()))
        if (isa<sim::DriverType>(argument.getType()))
          if (auto id = process.getArgAttrOfType<IntegerAttr>(
                  index, sim::metadata::DescriptorId::getNameStr()))
            ownedDrivers.insert(id.getUInt());
      process.walk([&](sim::SimContextDriverOp driver) {
        ownedDrivers.insert(driver.getId());
      });
      process.walk([&](sim::SimRefStoreOp write) {
        auto id = storageID(write.getReference(), process);
        if (id && computedInputs.contains(*process.getCodeUnitId()) &&
            computedStorage.contains(*id))
          sim::mark<sim::metadata::ContinuousStore>(write);
        if (process.getEntryKind() != sim::EntryKind::Continuous &&
            !sim::has<sim::metadata::ContinuousStore>(write))
          return;
        if (id)
          continuouslyDriven.insert(*id);
      });
    }
    for (auto decl : design.getOps<sim::SimStorageDeclOp>()) {
      // A reused HDL supply is an electrical root. Corruption rules for
      // ordinary functional state must leave the supply itself observable.
      if (implementedSupplies.contains(decl.getId()))
        continue;
      if (!decl.getHierarchicalName() ||
          decl.getLifetime() == sim::Lifetime::Automatic ||
          !contains(domain, *decl.getHierarchicalName()) ||
          inputStorage.contains(decl.getId()) ||
          (!preserveStorage && !referencedStorage.contains(decl.getId()) &&
           !decl.getObservabilityAttr()))
        continue;
      if (!sim::getPackedScalarType(decl.getType()))
        return decl.emitError(
            "initial UPF corruption supports packed integral state");
      targets.push_back({decl.getId(), decl.getType()});
    }
    for (auto decl : design.getOps<sim::SimDriverDeclOp>()) {
      if (!ownedDrivers.contains(decl.getId()))
        continue;
      if (!isa_and_nonnull<sim::LogicType>(
              sim::getPackedScalarType(decl.getType())))
        return decl.emitError(
            "initial UPF corruption supports packed logic drivers");
      targets.push_back({decl.getId(), decl.getType(), false, true});
    }
    // A domain's elements (IEEE 1801-2018 6.20) may hold nothing a power state
    // can corrupt, such as an empty leaf, so there is nothing to lower.
    if (targets.empty() && processes.empty() && !hasOutputPolicy) {
      if (condition.input)
        switchOnly(domain, condition);
      domain.erase();
      return success();
    }
    // A producer may update only foreign roots. Its published source policy
    // and epoch still cancel those activations and already-issued NBAs.
    if (targets.empty() && processes.empty())
      return domain.emitError(
          "switchable domain has no supported state or drivers");
    if (hasOutputPolicy) {
      if (outputs.empty())
        return domain.emitError(
            "isolation has no explicit output boundary to apply to");
      if (bindingIsolation &&
          outputs.size() != isolatedPorts.size() + repeatedPorts.size())
        return domain.emitError("isolation needs an executable connection "
                                "actor for each selected logical port");
      if (!bindingIsolation && domain.getIsolationStrategiesAttr())
        return domain.emitError(
            "selected isolation strategies require reflected port bindings");
      for (auto output : outputs) {
        auto port = bindingIsolation
                        ? portSupplies.portForActor(*output.getCodeUnitId())
                        : sim::SimPortDeclOp{};
        auto width = port ? sim::getPackedWidth(port.getType())
                          : std::optional<unsigned>{};
        if (port)
          if (auto repeater = repeatedPorts.lookup(port.getId())) {
            if (!width)
              return port.emitError("repeater requires a packed output port");
            if (failed(repeatOutput(output, domain, repeater, *width)))
              return failure();
            continue;
          }
        auto rule =
            port ? isolatedPorts.lookup(port.getId()) : isolationRules.front();
        auto isoName = rule.getControl().getValue();
        auto found = descriptors.find(isoName);
        if (found == descriptors.end() ||
            (contains(domain, isoName) &&
             !portSupplies.inputControl(isoName, boundaries)))
          return domain.emitError(
              "parent isolation requires a control outside the switchable domain");
        if (failed(isolation(output, domain, rule, found->second, width)))
          return failure();
      }
    }
    Location loc = domain.getLoc();
    std::string prefix = "__upf_" + domain.getSymName().str();
    Descriptor epoch = storage(loc, prefix + ".epoch", builder.getI64Type());
    bool exact = llvm::none_of(targets, [](Descriptor d) { return d.driver; });
    Descriptor previous{0, {}};
    if (!exact)
      previous = storage(loc, prefix + ".previous", builder.getI1Type());
    Descriptor restoration =
        storage(loc, prefix + ".normal", builder.getI1Type());
    for (auto process : processes) {
      WalkResult supported = process.walk([&](Operation *op) {
        StringRef name = op->getName().getStringRef();
        // IEEE 1801-2018 9.5.3 invalidates old delayed driver events too.
        // Those cancellation queues are outside the initial packed-NBA slice.
        if (name.contains("drive_inertial") ||
            name.contains("drive_delayed_net") ||
            isa<sim::SimOverrideOp, sim::SimDynamicOverrideOp,
                sim::SimReleaseOverrideOp>(op)) {
          op->emitError("delayed drivers and force/release inside a switchable "
                        "domain are not implemented");
          return WalkResult::interrupt();
        }
        if (auto enqueue = dyn_cast<sim::SimNBAEnqueueOp>(op))
          if (enqueue.getClockingOutputAttr()) {
            // IEEE 1801-2018 9.5.2 preserves HDL clocking semantics in NORMAL.
            enqueue.emitError("clocking-output NBAs in a switchable domain are "
                              "not implemented");
            return WalkResult::interrupt();
          }
        if (auto spawn = dyn_cast<sim::SimSpawnOp>(op)) {
          auto target = SymbolTable::lookupNearestSymbolFrom<sim::SimFuncOp>(
              spawn, spawn.getCalleeAttr());
          bool clockingOutput = false;
          if (target)
            target.walk([&](sim::SimNBAEnqueueOp enqueue) {
              clockingOutput |= bool(enqueue.getClockingOutputAttr());
            });
          // Clocking drives are outlined before this pass; their helper's
          // synthetic hierarchy is not a power-domain membership proof.
          if (clockingOutput)
            spawn.emitError("clocking-output NBAs in a switchable domain are "
                            "not implemented");
          else
            spawn.emitError("forked or outlined work inside a switchable "
                            "domain is not implemented");
          return WalkResult::interrupt();
        }
        if (auto call = dyn_cast<sim::SimCallOp>(op))
          if (failed(synchronousHelper(call)))
            return WalkResult::interrupt();
        if (analysis::mayRunForeignDesignCode(op) ||
            isa<sim::SimClassDirectCallOp, sim::SimClassVirtualCallOp,
                sim::SimClassVirtualTaskCallOp, sim::SimTaskCallOp>(op)) {
          // These calls do not expose the closed synchronous body audited
          // above. In particular an indirect method can enqueue an NBA that
          // would escape this domain's epoch and cancellation instrumentation.
          op->emitError("asynchronous or indirect calls inside a switchable "
                        "domain are not implemented");
          return WalkResult::interrupt();
        }
        return WalkResult::advance();
      });
      if (supported.wasInterrupted())
        return failure();
    }
    SmallVector<Descriptor> dependencies;
    {
      std::set<std::tuple<uint64_t, bool, bool>> seen;
      auto watch = [&](Descriptor descriptor) {
        for (auto source : supplyInputs(descriptor))
          if (seen.emplace(source.id, source.net, source.driver).second)
            dependencies.push_back(source);
      };
      for (auto path : controls)
        watch(descriptors.lookup(path));
      SmallVector<Descriptor> inputs;
      condition.gatherInputs(inputs);
      if (inputs.empty())
        inputs.push_back(condition.power);
      for (auto input : inputs)
        watch(input);
      if (condition.ground)
        watch(*condition.ground);
      for (auto source : condition.required)
        watch(source);
      for (auto source : condition.policyInputs)
        watch(source);
    }
    RetentionLoweringResult retention;
    if (domain.getRetentionsAttr() && !domain.getRetentionsAttr().empty()) {
      // IEEE 1801-2018 9.2.2/9.2.3: retention observes evaluated supply
      // publications. Raw switch-input writes may coalesce before evaluation;
      // an inline prediction must not latch a loss that never propagated.
      SmallVector<Descriptor> retentionDependencies{condition.power};
      if (condition.ground)
        retentionDependencies.push_back(*condition.ground);
      retentionDependencies.append(condition.required);
      retentionDependencies.append(condition.policyInputs);
      RetentionLoweringOptions options{
          design,
          domain,
          root,
          descriptors,
          supplies,
          stateControls,
          epoch,
          clocks.get(),
          retentionDependencies,
          [&](Location loc, StringRef name, Type type) {
            return storage(loc, name, type);
          },
          [&](Location loc, StringRef name, ArrayRef<Type> inputs,
              sim::EntryKind kind) {
            return function(loc, name, inputs, kind);
          },
          [&](OpBuilder &b, Location loc, Value ctx) {
            return condition.normal(b, loc, ctx, false);
          },
          [&](OpBuilder &b, Location loc, Value ctx, FlatSymbolRefAttr ref) {
            return readSupplyStorage(b, loc, ctx,
                                     supplies.lookup(ref.getValue()));
          },
          [&](FlatSymbolRefAttr ref) {
            return SmallVector<Descriptor>{supplies.lookup(ref.getValue())};
          },
          retentionPlans[domain]};
      if (failed(lowerRetentions(options, retention)))
        return failure();
      llvm::append_range(retainedWrites, retention.writes);
    }
    // Ordinary procedural updates are handled once after all physical domain
    // owners and final retained roots are known. Preserve both source and
    // destination policy rather than rewriting in domain declaration order.
    // Protected roots cannot publish a loss after startup. Avoid clock
    // snapshots when every input to the primary policy is immutable.
    auto immutable = [&](Descriptor d) {
      return immutableSupplies.contains(d.id) && !computed.contains(d.id);
    };
    bool qualifyClock = condition.input || !immutable(condition.power) ||
                        (condition.ground && !immutable(*condition.ground)) ||
                        !llvm::all_of(condition.required, immutable) ||
                        !llvm::all_of(condition.policyInputs, immutable);
    WriteDomain writes;
    writes.name = domain.getSymName().str();
    writes.epoch = epoch;
    writes.exact = exact;
    writes.immutable = !qualifyClock;
    writes.dependencies = dependencies;
    writes.normal = [condition](OpBuilder &b, Location loc, Value ctx) {
      return condition.normal(b, loc, ctx, false);
    };
    writes.retained = retention.storage;
    for (auto target : targets)
      if (!target.driver && !retention.storage.contains(target.id))
        writes.ordinary.insert(target.id);
    for (auto process : processes)
      writes.actors.insert(process);
    writeDomains.push_back(std::move(writes));
    for (auto process : processes) {
      if (failed(gate(process, condition, restoration, epoch,
                      exact && qualifyClock,
                      !retention.publishedProcesses.contains(process))))
        return failure();
    }
    if (exact) {
      SmallVector<Descriptor> ordinary;
      for (auto target : targets)
        if (!retention.storage.contains(target.id))
          ordinary.push_back(target);
      if (failed(exactLoss(condition, prefix, epoch, restoration, ordinary)))
        return failure();
    }
    auto monitor = function(loc, prefix + ".monitor",
                            {sim::ContextType::get(builder.getContext())},
                            sim::EntryKind::Always);
    sim::mark<sim::metadata::PowerMonitor>(monitor);
    Block &entry = monitor.getBody().front();
    Block *loop = new Block, *loss = exact ? nullptr : new Block,
          *wait = new Block;
    monitor.getBody().push_back(loop);
    if (loss)
      monitor.getBody().push_back(loss);
    monitor.getBody().push_back(wait);
    builder.setInsertionPointToEnd(&entry);
    Value context = entry.getArgument(0),
          epochRef = handle(builder, loc, context, epoch);
    Value previousRef;
    if (!exact)
      previousRef = handle(builder, loc, context, previous);
    Value normalRef = handle(builder, loc, context, restoration);
    SmallVector<Value> watched;
    for (StringRef path : controls)
      watched.push_back(
          handle(builder, loc, context, descriptors.lookup(path)));
    llvm::DenseSet<uint64_t> supplyIDs;
    auto watch = [&](Descriptor supply) {
      if (supplyIDs.insert(supply.id).second)
        watched.push_back(handle(builder, loc, context, supply));
    };
    SmallVector<Descriptor> inputs;
    condition.gatherInputs(inputs);
    if (inputs.empty())
      inputs.push_back(condition.power);
    for (auto input : inputs)
      watch(input);
    if (condition.ground)
      watch(*condition.ground);
    for (auto supply : condition.required)
      if (!condition.input || supply.id != condition.power.id)
        watch(supply);
    for (auto supply : condition.policyInputs)
      if (!condition.input || supply.net || supply.driver ||
          supply.id != condition.power.id)
        watch(supply);
    cf::BranchOp::create(builder, loc, loop);
    builder.setInsertionPointToEnd(loop);
    if (condition.input) {
      Value output = handle(builder, loc, context, condition.power);
      Value value = condition.drivenSupply(builder, loc, context);
      storeSupplyStorage(builder, loc, output, condition.power, value);
    }
    Value on = condition.normal(builder, loc, context, !exact);
    // Exact retention policy snapshots publish restored values before this
    // aggregate NORMAL readiness can reactivate level-sensitive consumers.
    store(builder, loc, normalRef, on);
    // 6.22: explicit ON/PARTIAL and OFF conflicts also diagnose when no
    // functional target needs corruption (the switch-only path above).
    reportSwitchConflict(domain, condition, context);
    if (exact) {
      cf::BranchOp::create(builder, loc, wait);
    } else {
      Value wasOn = load(builder, loc, previousRef);
      store(builder, loc, previousRef, on);
      Value off = arith::XOrIOp::create(
          builder, loc, on, arith::ConstantIntOp::create(builder, loc, 1, 1));
      Value falling = arith::AndIOp::create(builder, loc, wasOn, off);
      cf::CondBranchOp::create(builder, loc, falling, loss, wait);
      builder.setInsertionPointToEnd(loss);
      Value oldEpoch = load(builder, loc, epochRef);
      Value nextEpoch = arith::AddIOp::create(
          builder, loc, oldEpoch,
          arith::ConstantIntOp::create(builder, loc, 1, 64));
      store(builder, loc, epochRef, nextEpoch);
      for (Descriptor target : targets) {
        if (!target.driver && retention.storage.contains(target.id))
          continue;
        // IEEE 1801-2018 9.5.1/9.6.2: corruption uses the HDL type's default
        // initial value, independently of explicit declaration initializers.
        Value reference = handle(builder, loc, context, target);
        if (!target.driver) {
          uint64_t width = *sim::getPackedWidth(target.type);
          sim::SimPowerCancelNBAOp::create(builder, loc, context, reference,
                                           width);
        }
        store(builder, loc, reference, corrupt(builder, loc, target.type));
        if (!target.driver && continuouslyDriven.contains(target.id))
          sim::mark<sim::metadata::ContinuousStore>(
              &*std::prev(builder.getInsertionPoint()));
      }
      cf::BranchOp::create(builder, loc, wait);
    }
    builder.setInsertionPointToEnd(wait);
    // IEEE 1801-2018 9.2.2: referenced ON/PARTIAL/OFF/ERROR controls and input
    // supplies reevaluate the switch, including voltage-only changes.
    if (watched.empty())
      sim::SimReturnOp::create(builder, loc, ValueRange{});
    else
      sim::SimSuspendAnyOp::create(
          builder, loc, watched,
          builder.getDenseI32ArrayAttr(SmallVector<int32_t>(watched.size(), 0)),
          schedule::ContinuationSiteAttr{}, sim::EventRegionAttr{}, loop);
    Operation *firstSpawn = nullptr;
    for (Operation &op : root.getBody().front())
      if (isa<sim::SimSpawnOp>(op)) {
        firstSpawn = &op;
        break;
      }
    builder.setInsertionPoint(
        firstSpawn ? firstSpawn : root.getBody().front().getTerminator());
    Value rootContext = root.getArgument(0);
    store(builder, loc, handle(builder, loc, rootContext, epoch),
          arith::ConstantIntOp::create(builder, loc, 0, 64));
    if (!exact)
      store(builder, loc, handle(builder, loc, rootContext, previous),
            arith::ConstantIntOp::create(builder, loc, 1, 1));
    // Seed before spawning HDL actors, avoiding a false restoration event
    // when the domain starts NORMAL. Guards still evaluate raw controls inline
    // so clock/NBA execution never depends on monitor scheduling order.
    store(builder, loc, handle(builder, loc, rootContext, restoration),
          condition.normal(builder, loc, rootContext));
    sim::SimSpawnOp::create(builder, loc, monitor.getSymNameAttr(),
                            ValueRange{rootContext}, ArrayAttr{}, ArrayAttr{});
    domain.erase();
    return success();
  }
};
struct ElaborateUPFPass
    : PassWrapper<ElaborateUPFPass, OperationPass<ModuleOp>> {
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(ElaborateUPFPass)
  ElaborateUPFPass() = default;
  ElaborateUPFPass(const ElaborateUPFPass &other) : PassWrapper(other) {}
  explicit ElaborateUPFPass(bool preserve) { preserveVPIStorage = preserve; }
  Option<bool> preserveVPIStorage{
      *this, "preserve-vpi-storage",
      llvm::cl::desc("Retain storage observable through VPI inventory"),
      llvm::cl::init(true)};
  StringRef getArgument() const final { return "elaborate-upf"; }
  void getDependentDialects(DialectRegistry &registry) const override {
    registry.insert<sim::TalosSimulationDialect, arith::ArithDialect,
                    cf::ControlFlowDialect>();
  }
  void runOnOperation() override {
    if (failed(normalizeUPFSupplyEquivalences(getOperation()))) {
      signalPassFailure();
      return;
    }
    SmallVector<upf::UPFSupplyEquivalenceOp> equivalences(
        getOperation().getOps<upf::UPFSupplyEquivalenceOp>());
    SmallVector<upf::UPFDomainOp> domains(
        getOperation().getOps<upf::UPFDomainOp>());
    SmallVector<upf::UPFSupplyOp> supplies(
        getOperation().getOps<upf::UPFSupplyOp>());
    SmallVector<upf::UPFSupplySetOp> sets(
        getOperation().getOps<upf::UPFSupplySetOp>());
    SmallVector<upf::UPFHDLSupplyInputOp> hdlSupplyInputs(
        getOperation().getOps<upf::UPFHDLSupplyInputOp>());
    SmallVector<upf::UPFStateGroupOp> groups(
        getOperation().getOps<upf::UPFStateGroupOp>());
    SmallVector<upf::UPFReplayOp> replays(
        getOperation().getOps<upf::UPFReplayOp>());
    SmallVector<upf::UPFCompositeDomainOp> composites(
        getOperation().getOps<upf::UPFCompositeDomainOp>());
    SmallVector<upf::UPFHierarchyOp> hierarchies(
        getOperation().getOps<upf::UPFHierarchyOp>());
    SmallVector<upf::UPFRetentionElementsOp> retentionElements(
        getOperation().getOps<upf::UPFRetentionElementsOp>());
    SmallVector<upf::UPFModelAttributesOp> modelAttributes(
        getOperation().getOps<upf::UPFModelAttributesOp>());
    SmallVector<upf::UPFDesignAttributesOp> designAttributes(
        getOperation().getOps<upf::UPFDesignAttributesOp>());
    SmallVector<upf::UPFPortAttributesOp> portAttributes(
        getOperation().getOps<upf::UPFPortAttributesOp>());
    SmallVector<upf::UPFContextsOp> contexts(
        getOperation().getOps<upf::UPFContextsOp>());
    SmallVector<upf::UPFAssertionControlOp> assertionRules(
        getOperation().getOps<upf::UPFAssertionControlOp>());
    bool accesses = false;
    getOperation().walk([&](Operation *op) {
      accesses |= isa<sim::SimSupplyControlOp, sim::SimSupplyStateSetOp,
                      sim::SimSupplyReadOp, upf::UPFSetPowerStateOp,
                      upf::UPFPortBindingOp, upf::UPFPortValueOp>(op);
    });
    if (domains.empty() && composites.empty() && supplies.empty() &&
        sets.empty() && hdlSupplyInputs.empty() && groups.empty() &&
        replays.empty() && equivalences.empty() && hierarchies.empty() &&
        retentionElements.empty() && modelAttributes.empty() &&
        designAttributes.empty() && portAttributes.empty() &&
        contexts.empty() && assertionRules.empty() && !accesses) {
      getOperation()->removeAttr(upf::partialOnTranslationName);
      return;
    }
    if (failed(resolveUPFDomainExtents(getOperation()))) {
      signalPassFailure();
      return;
    }
    if (failed(normalizeUPFPortDesignAttributes(getOperation())) ||
        failed(validateUPFDesignAttributeBehavior(getOperation()))) {
      signalPassFailure();
      return;
    }
    designAttributes.assign(
        getOperation().getOps<upf::UPFDesignAttributesOp>().begin(),
        getOperation().getOps<upf::UPFDesignAttributesOp>().end());
    domains.assign(getOperation().getOps<upf::UPFDomainOp>().begin(),
                   getOperation().getOps<upf::UPFDomainOp>().end());
    auto designs = getOperation().getOps<sim::SimDesignOp>();
    if (!llvm::hasSingleElement(designs)) {
      getOperation().emitError("UPF requires exactly one simulation design");
      signalPassFailure();
      return;
    }
    bool preserve = preserveVPIStorage;
    getOperation().walk([&](Operation *op) {
      preserve |=
          isa<sim::SimDumpOpenOp, sim::SimDumpOpenStringOp, sim::SimDumpVarsOp,
              sim::SimDumpPortsOp, sim::SimDumpAllOp>(op);
    });
    PortSupplyAnalysis portSupplies(getOperation(), *designs.begin());
    if (failed(portSupplies.initialize())) {
      signalPassFailure();
      return;
    }
    Lowering lowering(*designs.begin(), preserve, portSupplies);
    if (failed(lowering.validateSupplySetControls(sets)) ||
        failed(lowering.driveUndrivenPorts(domains)) ||
        failed(lowering.prepareSupplies(supplies)) ||
        failed(lowering.driveHDLSupplyInputs(hdlSupplyInputs))) {
      signalPassFailure();
      return;
    }
    lowering.stateControls =
        planPowerStateControls(getOperation(), sets, groups, lowering.supplies,
                               [&](Location loc, StringRef name, Type type) {
                                 return lowering.storage(loc, name, type);
                               });
    for (auto domain : domains)
      if (domain.getInputAttr()) {
        auto condition = std::make_unique<PowerCondition>(
            domain, lowering.descriptors, lowering.supplies,
            lowering.stateControls);
        lowering.computed.try_emplace(condition->power.id,
                                      std::move(condition));
      }
    for (auto &entry : lowering.computed) {
      auto &condition = *entry.second;
      for (unsigned index = 0; index < condition.inputCount(); ++index)
        if (auto source = lowering.computed.find(condition.inputAt(index).id);
            source != lowering.computed.end())
          condition.setProducer(index, source->second.get());
    }
    llvm::DenseSet<const PowerCondition *> checked;
    // Visit switch roots in domain IR order for a stable diagnostic when
    // the same cycle can be reached from more than one switch.
    for (auto domain : domains) {
      if (!domain.getInputAttr())
        continue;
      auto planned = lowering.computed.find(
          lowering.supplies.lookup(domain.getPower()).id);
      if (planned == lowering.computed.end()) {
        domain.emitError("no planned source for power-switch output");
        signalPassFailure();
        return;
      }
      const PowerCondition *start = planned->second.get();
      if (checked.contains(start))
        continue;
      llvm::DenseSet<const PowerCondition *> path{start};
      SmallVector<std::pair<const PowerCondition *, unsigned>> pending{{start, 0}};
      while (!pending.empty()) {
        auto &[stage, next] = pending.back();
        if (next == stage->inputCount()) {
          path.erase(stage);
          checked.insert(stage);
          pending.pop_back();
          continue;
        }
        auto producer = stage->producerAt(next++);
        if (!producer || checked.contains(producer))
          continue;
        if (!path.insert(producer).second) {
          emitError(producer->switchLocation,
                    "cyclic UPF power switch dependency");
          signalPassFailure();
          return;
        }
        pending.push_back({producer, 0});
      }
    }
    if (failed(planRetentions(lowering.design, lowering.root,
                              lowering.descriptors, lowering.supplies,
                              lowering.retentionPlans))) {
      signalPassFailure();
      return;
    }
    // Replay resolves controlling policies and startup actors while the
    // physical domain operations still exist. apply() consumes those ops.
    auto replayPlans =
        planReplays(lowering.design, lowering.root, replays, domains);
    if (failed(replayPlans)) {
      signalPassFailure();
      return;
    }
    for (auto [ordinal, entry] : llvm::enumerate(*replayPlans))
      if (failed(lowering.monitorReplay(
              cast<upf::UPFDomainOp>(entry.first.first),
              dyn_cast_or_null<upf::UPFDomainOp>(entry.first.second), ordinal,
              entry.second))) {
        signalPassFailure();
        return;
      }
    for (auto replay : replays)
      replay.erase();
    if (failed(lowering.monitorAssertions(assertionRules))) {
      signalPassFailure();
      return;
    }
    for (auto domain : domains)
      if (failed(lowering.apply(domain))) {
        signalPassFailure();
        return;
      }
    if (lowering.clocks &&
        failed(lowerOrdinaryUPFWrites(OrdinaryWriteOptions{
            lowering.design, lowering.root, lowering.originalFunctions,
            lowering.originalStorage, lowering.writeDomains,
            lowering.retainedWrites, *lowering.clocks,
            [&](Location loc, StringRef name, Type type) {
              return lowering.storage(loc, name, type);
            },
            [&](Location loc, StringRef name, ArrayRef<Type> inputs,
                sim::EntryKind kind) {
              return lowering.function(loc, name, inputs, kind);
            }}))) {
      signalPassFailure();
      return;
    }
    if (lowering.clocks && failed(lowering.clocks->finalize())) {
      signalPassFailure();
      return;
    }
    auto supplyStorage = [&](Location loc, StringRef name, Type type) {
      return lowering.storage(loc, name, type).id;
    };
    if (failed(lowerSupplyAccesses(*designs.begin(), lowering.supplyTable,
                                   lowering.stateControls, supplyStorage))) {
      signalPassFailure();
      return;
    }
    SmallVector<upf::UPFStateTransitionsOp> transitions(
        getOperation().getOps<upf::UPFStateTransitionsOp>());
    if (failed(lowering.monitorStates(sets, transitions))) {
      signalPassFailure();
      return;
    }
    auto readSupply = [&](Location loc, Value context, FlatSymbolRefAttr ref) {
      return lowering.readSupply(loc, context,
                                 lowering.supplies.lookup(ref.getValue()));
    };
    auto supplyDependencies = [&](FlatSymbolRefAttr ref) {
      return lowering.supplyInputs(lowering.supplies.lookup(ref.getValue()));
    };
    auto createMonitor = [&](Location loc, StringRef name) {
      auto context = sim::ContextType::get(&getContext());
      auto monitor =
          lowering.function(loc, (Twine("__upf_group.") + name).str(),
                            {context}, sim::EntryKind::Always);
      sim::mark<sim::metadata::PowerMonitor>(monitor);
      lowering.spawnPowerStateMonitor(loc, monitor);
      return monitor;
    };
    auto allocateState = [&](Location loc, StringRef name, Type type) {
      return lowering.storage(loc, name, type);
    };
    if (failed(lowerPowerStateGroups(
            groups,
            {lowering.builder, lowering.descriptors, lowering.stateControls,
             readSupply, supplyDependencies, createMonitor, allocateState},
            transitions))) {
      signalPassFailure();
      return;
    }
    for (auto group : groups)
      group.erase();
    for (auto composite : composites)
      composite.erase();
    for (auto hierarchy : hierarchies)
      hierarchy.erase();
    for (auto list : retentionElements)
      list.erase();
    for (auto model : modelAttributes)
      model.erase();
    for (auto annotation : designAttributes)
      annotation.erase();
    for (auto annotation : portAttributes)
      annotation.erase();
    for (auto context : contexts)
      context.erase();
    SmallVector<upf::UPFPortBindingOp> portBindings(
        lowering.design.getOps<upf::UPFPortBindingOp>());
    for (auto binding : portBindings)
      binding.erase();
    SmallVector<upf::UPFPortValueOp> portValues;
    lowering.design.walk(
        [&](upf::UPFPortValueOp value) { portValues.push_back(value); });
    for (auto value : portValues) {
      value.getResult().replaceAllUsesWith(value.getInput());
      value.erase();
    }
    for (auto catalog : transitions)
      catalog.erase();
    for (auto input : hdlSupplyInputs)
      input.erase();
    for (auto set : sets)
      set.erase();
    for (auto equivalence : equivalences)
      equivalence.erase();
    // IEEE 1801-2018 4.5.8 (upf.txt:2276-2293) uses these annotations
    // for voltage compatibility analysis. They have no simulation effects.
    for (auto variation : llvm::make_early_inc_range(
             getOperation().getOps<upf::UPFSupplyVariationOp>()))
      variation.erase();
    for (auto correlation : llvm::make_early_inc_range(
             getOperation().getOps<upf::UPFSupplyCorrelationOp>()))
      correlation.erase();
    for (auto supply : supplies)
      supply.erase();
    getOperation()->removeAttr(upf::partialOnTranslationName);
  }
};
} // namespace
std::unique_ptr<Pass> createElaborateUPFPass(bool preserveVPIStorage) {
  return std::make_unique<ElaborateUPFPass>(preserveVPIStorage);
}
} // namespace talos
