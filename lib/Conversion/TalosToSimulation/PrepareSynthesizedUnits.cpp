//===- PrepareSynthesizedUnits.cpp - Synthesized code units ---------------===//
//
// The code that no source statement spells out: the body of each extern
// fork/join interface task (one call per provider), a shared helper for each
// plain object.randomize() plan that several calls use, and implicit
// constructors; and the class method declarations that dispatch binds to
// their implementations.
//
//===----------------------------------------------------------------------===//

#include "PrepareDesign.h"

#include "Detail.h"
#include "PrepareCaptures.h"
#include "PrepareDeclarations.h"
#include "PrepareTopology.h"
#include "PrepareUnits.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Simulation/SimulationVPI.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/SymbolTable.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/ADT/TypeSwitch.h"

#include <functional>
#include <optional>

using namespace mlir;

namespace talos::simlowering {

void DesignPreparation::synthesizeCodeUnits() {
  // IEEE 1800-2017 25.7.4 defines an extern fork/join interface task as one
  // concurrent call to every elaborated provider. Materialize that contract
  // only for designs that contain such a task: the ordinary direct-call and
  // virtual-interface machinery continues to call the interface stub, while
  // its prepared body becomes a static spawn/join aggregate with no runtime
  // dispatch inventory.
  if (!preparedUnits.externForkJoinTargets.empty()) {
    [&]() LLVM_ATTRIBUTE_NOINLINE {
      llvm::DenseMap<Operation *, PreparedUnit *> unitsBySource;
      unitsBySource.reserve(units.size());
      for (PreparedUnit &unit : units)
        unitsBySource.try_emplace(unit.source, &unit);

      llvm::DenseSet<uint64_t> codeUnitIDs;
      codeUnitIDs.insert(rootCodeUnitID);
      for (const PreparedUnit &unit : units)
        codeUnitIDs.insert(unit.id);

      SmallVector<Operation *> orderedStubs;
      orderedStubs.reserve(preparedUnits.externForkJoinTargets.size());
      for (const auto &aggregation : preparedUnits.externForkJoinTargets)
        orderedStubs.push_back(aggregation.first);
      llvm::sort(orderedStubs, [](Operation *lhs, Operation *rhs) {
        return getHierarchyName(lhs) < getHierarchyName(rhs);
      });

      OpBuilder aggregateBuilder =
          OpBuilder::atBlockEnd(&design.getBody().front());
      for (Operation *stubSource : orderedStubs) {
        PreparedUnit *stubUnit = unitsBySource.lookup(stubSource);
        auto stub =
            dyn_cast_or_null<semantic::SVSubroutineSymbolOp>(stubSource);
        if (!stubUnit || !stubUnit->function ||
            stubUnit->entryKind != sim::EntryKind::Task || !stub) {
          emitError(getSemanticLocation(stubSource))
              << "interface extern fork/join task has no prepared task unit";
          invalid = true;
          continue;
        }
        sim::SimFuncOp aggregate = stubUnit->function;
        Location location = getSemanticLocation(stubSource);

        // Context and formal arguments form the shared public prefix. Direct
        // task output/inout formals additionally carry one copy-out reference.
        unsigned publicArguments = 1;
        for (Operation *child : getChildren(stubSource)) {
          auto formal = dyn_cast<semantic::SVFormalArgumentSymbolOp>(child);
          if (!formal)
            continue;
          ++publicArguments;
          if (formal.getDirection() == semantic::SVArgumentDirection::Out ||
              formal.getDirection() == semantic::SVArgumentDirection::InOut)
            ++publicArguments;
        }
        if (aggregate.getNumArguments() < publicArguments) {
          emitError(location)
              << "interface extern fork/join task has an incomplete formal ABI";
          invalid = true;
          continue;
        }

        llvm::StringMap<unsigned> aggregateCaptures;
        if (ArrayAttr bindings = sim::get<sim::metadata::Bindings>(aggregate)) {
          for (Attribute attribute : bindings) {
            auto binding = dyn_cast<sim::ArgumentBindingAttr>(attribute);
            if (!binding || binding.getArgument() < publicArguments)
              continue;
            auto inserted = aggregateCaptures.try_emplace(
                binding.getPath().getValue(), binding.getArgument());
            if (!inserted.second &&
                inserted.first->second != binding.getArgument()) {
              emitError(location)
                  << "interface extern fork/join task has an ambiguous capture "
                     "binding for '"
                  << binding.getPath().getValue() << "'";
              invalid = true;
            }
          }
        }
        if (invalid)
          continue;

        SmallVector<sim::SimFuncOp> branches;
        SmallVector<SmallVector<unsigned>> branchArguments;
        auto aggregation = preparedUnits.externForkJoinTargets.find(stubSource);
        assert(aggregation != preparedUnits.externForkJoinTargets.end());
        ArrayRef<Operation *> providers = aggregation->second;
        branches.reserve(providers.size());
        for (auto [providerIndex, providerSource] :
             llvm::enumerate(providers)) {
          PreparedUnit *providerUnit = unitsBySource.lookup(providerSource);
          if (!providerUnit || !providerUnit->function ||
              providerUnit->entryKind != sim::EntryKind::Task) {
            emitError(getSemanticLocation(providerSource))
                << "interface extern fork/join provider has no prepared task "
                   "unit";
            invalid = true;
            break;
          }
          sim::SimFuncOp provider = providerUnit->function;
          if (provider.getNumArguments() < publicArguments) {
            emitError(getSemanticLocation(providerSource))
                << "interface extern fork/join provider has an incomplete "
                   "formal ABI";
            invalid = true;
            break;
          }
          bool incompatible = false;
          for (unsigned argument = 0; argument != publicArguments; ++argument)
            incompatible |= aggregate.getArgumentTypes()[argument] !=
                            provider.getArgumentTypes()[argument];
          if (incompatible) {
            emitError(getSemanticLocation(providerSource))
                << "interface extern fork/join provider prepared formal ABI "
                   "does not match its interface task";
            invalid = true;
            break;
          }

          llvm::DenseMap<unsigned, StringRef> providerCapturePaths;
          if (ArrayAttr bindings = sim::get<sim::metadata::Bindings>(provider))
            for (Attribute attribute : bindings)
              if (auto binding = dyn_cast<sim::ArgumentBindingAttr>(attribute);
                  binding && binding.getArgument() >= publicArguments)
                providerCapturePaths.try_emplace(binding.getArgument(),
                                                 binding.getPath().getValue());

          SmallVector<unsigned> providerOperandArguments;
          providerOperandArguments.reserve(provider.getNumArguments());
          for (unsigned argument = 0; argument != publicArguments; ++argument)
            providerOperandArguments.push_back(argument);
          for (unsigned argument = publicArguments;
               argument != provider.getNumArguments(); ++argument) {
            auto path = providerCapturePaths.find(argument);
            auto aggregateArgument = path == providerCapturePaths.end()
                                         ? aggregateCaptures.end()
                                         : aggregateCaptures.find(path->second);
            if (aggregateArgument == aggregateCaptures.end() ||
                aggregate.getArgumentTypes()[aggregateArgument->second] !=
                    provider.getArgumentTypes()[argument]) {
              emitError(getSemanticLocation(providerSource))
                  << "interface extern fork/join provider capture has no "
                     "matching aggregate argument";
              invalid = true;
              break;
            }
            providerOperandArguments.push_back(aggregateArgument->second);
          }
          if (invalid)
            break;

          std::string hierarchy = (Twine(getHierarchyName(stubSource)) +
                                   ".$extern_forkjoin." + Twine(providerIndex))
                                      .str();
          uint64_t codeUnitID = stableCodeUnitID(hierarchy);
          if (!codeUnitIDs.insert(codeUnitID).second) {
            emitError(location)
                << "stable code-unit ID collision for '" << hierarchy << "'";
            invalid = true;
            break;
          }
          std::string symbol = (Twine(aggregate.getSymName()) +
                                ".extern_forkjoin." + Twine(providerIndex))
                                   .str();
          uint64_t scopeID =
              codeUnitDeclarations.lookup(stubSource).getScopeId();
          sim::SimCodeUnitDeclOp::create(
              aggregateBuilder, location, codeUnitID, scopeID,
              sim::EntryKind::Fork, aggregateBuilder.getStringAttr(hierarchy),
              aggregateBuilder.getStringAttr(
                  "interface extern fork/join branch"),
              aggregateBuilder.getUnitAttr());

          SmallVector<Type> branchInputs;
          SmallVector<DictionaryAttr> argumentAttrs;
          branchInputs.reserve(providerOperandArguments.size());
          argumentAttrs.reserve(providerOperandArguments.size());
          for (unsigned argument : providerOperandArguments) {
            branchInputs.push_back(aggregate.getArgumentTypes()[argument]);
            argumentAttrs.push_back(aggregate.getArgAttrDict(argument));
          }
          SmallVector<NamedAttribute> attributes{
              aggregateBuilder.getNamedAttr(
                  "code_unit_id",
                  aggregateBuilder.getI64IntegerAttr(codeUnitID)),
              aggregateBuilder.getNamedAttr("internal",
                                            aggregateBuilder.getUnitAttr()),
              sim::named<sim::metadata::HierarchicalName>(
                  aggregateBuilder.getStringAttr(hierarchy))};
          const StringRef inheritedAttributes[] = {
              sim::metadata::DelayScale::getNameStr(),
              sim::metadata::DelayQuantum::getNameStr(), "home_region",
              "domain"};
          for (StringRef name : inheritedAttributes)
            if (Attribute attribute = aggregate->getAttr(name))
              attributes.push_back(
                  aggregateBuilder.getNamedAttr(name, attribute));
          sim::SimFuncOp branch = sim::SimFuncOp::create(
              aggregateBuilder, location, symbol,
              FunctionType::get(context, branchInputs, {}),
              sim::EntryKind::Fork, attributes, argumentAttrs);
          SymbolTable::setSymbolVisibility(branch,
                                           SymbolTable::Visibility::Private);
          schedule::set<schedule::Field::InheritHome>(
              branch, aggregateBuilder.getUnitAttr());
          Block &entry = branch.getBody().front();
          auto aggregateControlID =
              sim::get<sim::metadata::ControlTargetId>(aggregate);
          Block *controlExit = nullptr;
          Block *callBlock = &entry;
          Value controlActivation;
          if (aggregateControlID) {
            controlExit = new Block();
            branch.getBody().push_back(controlExit);
            callBlock = new Block();
            branch.getBody().push_back(callBlock);
            OpBuilder entryBuilder = OpBuilder::atBlockEnd(&entry);
            controlActivation = sim::SimControlEnterOp::create(
                entryBuilder, location, aggregateControlID);
            sim::SimControlBoundaryOp::create(
                entryBuilder, location, controlActivation, ValueRange{},
                schedule::ContinuationSiteAttr{}, controlExit, callBlock);
            OpBuilder exitBuilder = OpBuilder::atBlockEnd(controlExit);
            sim::SimReturnOp::create(exitBuilder, location, ValueRange{});
          }
          Block *continuation = new Block();
          branch.getBody().push_back(continuation);
          SmallVector<Value> providerOperands;
          providerOperands.append(entry.getArguments().begin(),
                                  entry.getArguments().end());
          OpBuilder branchBuilder = OpBuilder::atBlockEnd(callBlock);
          sim::SimTaskCallOp::create(
              branchBuilder, location,
              FlatSymbolRefAttr::get(context, provider.getSymName()),
              providerOperands,
              branchBuilder.getI64IntegerAttr(providerOperands.size()),
              schedule::ContinuationSiteAttr{}, continuation);
          OpBuilder continuationBuilder = OpBuilder::atBlockEnd(continuation);
          if (controlActivation) {
            sim::SimControlLeaveOp::create(continuationBuilder, location,
                                           controlActivation);
            cf::BranchOp::create(continuationBuilder, location, controlExit);
          } else {
            sim::SimReturnOp::create(continuationBuilder, location,
                                     ValueRange{});
          }
          sim::mark<sim::metadata::Lowered>(branch);
          branches.push_back(branch);
          branchArguments.push_back(std::move(providerOperandArguments));
        }
        if (invalid)
          continue;

        Region &body = aggregate.getBody();
        body.getBlocks().clear();
        Block *entry = new Block();
        body.push_back(entry);
        for (Type input : aggregate.getArgumentTypes())
          entry->addArgument(input, location);
        OpBuilder bodyBuilder = OpBuilder::atBlockEnd(entry);
        if (branches.empty()) {
          Value contextValue = entry->getArgument(0);
          Value descriptor = arith::ConstantOp::create(
              bodyBuilder, location, bodyBuilder.getI32Type(),
              bodyBuilder.getI32IntegerAttr(static_cast<int32_t>(0x80000002u)));
          Value message = sim::SimBytesConstantOp::create(
                              bodyBuilder, location,
                              "ERROR: interface extern fork/join task has no "
                              "implementation")
                              .getResult();
          sim::SimDisplayOp::create(
              bodyBuilder, location, contextValue, descriptor,
              ValueRange{message}, true, sim::Radix::Decimal,
              bodyBuilder.getDenseI32ArrayAttr({0}),
              sim::get<sim::metadata::HierarchicalName>(aggregate),
              StringAttr{}, sim::get<sim::metadata::DelayScale>(aggregate),
              IntegerAttr{});
          sim::SimErrorOp::create(bodyBuilder, location, contextValue);
          sim::SimReturnOp::create(bodyBuilder, location, ValueRange{});
        } else {
          SmallVector<Value> processes;
          for (auto [branch, arguments] :
               llvm::zip_equal(branches, branchArguments)) {
            SmallVector<Value> operands;
            operands.reserve(arguments.size());
            for (unsigned argument : arguments)
              operands.push_back(entry->getArgument(argument));
            processes.push_back(sim::SimSpawnOp::create(bodyBuilder, location,
                                                        branch.getSymNameAttr(),
                                                        operands, ArrayAttr{},
                                                        ArrayAttr{})
                                    .getProcess());
          }
          Block *continuation = new Block();
          body.push_back(continuation);
          sim::SimSuspendJoinOp::create(
              bodyBuilder, location, sim::JoinKind::All, processes,
              processes.size(), schedule::ContinuationSiteAttr{},
              sim::EventRegionAttr{}, continuation);
          OpBuilder continuationBuilder = OpBuilder::atBlockEnd(continuation);
          sim::SimReturnOp::create(continuationBuilder, location, ValueRange{});
        }
        sim::mark<sim::metadata::Lowered>(aggregate);
      }
    }();
  }
  if (invalid)
    return abort();

  // Plain object.randomize() has one immutable plan per target class. Generic
  // UVM code can invoke the same set of plans from many class specializations;
  // expanding every plan into every caller creates hundreds of thousands of
  // duplicate SSA operations. Materialize each plain plan once as a private
  // class helper and leave only the dynamic type tests and helper calls in the
  // original units. Calls with inline constraints, explicit property lists,
  // checker mode, or constraint restrictions remain local to their caller.
  struct SharedRandomizeAlternative {
    semantic::SVCallExpressionOp call;
    sim::SimFuncOp parent;
    unsigned depth;
  };
  llvm::StringMap<SmallVector<SharedRandomizeAlternative>> sharedPlans;
  for (PreparedUnit &unit : units) {
    if (!unit.function)
      continue;
    unit.function.walk([&](semantic::SVCallExpressionOp call) {
      bool classDispatch = sim::has<sim::metadata::RandomizeDispatch>(call);
      bool nestedDispatch =
          sim::has<sim::metadata::RandomizeNestedDispatch>(call);
      if ((!classDispatch && !nestedDispatch) ||
          call.getHasInlineConstraints() || call.getArgumentCount() != 1 ||
          sim::has<sim::metadata::RandomizeCheckerOnly>(call) ||
          sim::has<sim::metadata::RandomizeExplicitProperties>(call))
        return;
      auto restrictions = call.getConstraintRestrictions();
      if (restrictions && !restrictions.empty())
        return;
      unsigned depth = 0;
      for (Operation *ancestor = call->getParentOp();
           ancestor && ancestor != unit.function;
           ancestor = ancestor->getParentOp())
        depth += isa<semantic::SVCallExpressionOp>(ancestor);
      for (Operation *child : getChildren(call)) {
        auto alternative = dyn_cast<semantic::SVCallExpressionOp>(child);
        auto planClass =
            alternative
                ? sim::get<sim::metadata::RandomizePlanClass>(alternative)
                : FlatSymbolRefAttr{};
        if (!planClass ||
            (!sim::has<sim::metadata::Randomize>(alternative) &&
             !sim::has<sim::metadata::RandomizeNestedDispatch>(alternative)))
          continue;
        std::string key =
            (Twine(classDispatch ? "class|" : "nested|") + planClass.getValue())
                .str();
        if (nestedDispatch) {
          llvm::raw_string_ostream stream(key);
          stream << '|';
          if (Attribute field =
                  sim::get<sim::metadata::RandomizeNestedDispatchField>(call))
            field.print(stream);
          if (Attribute path = call->getAttr(
                  sim::metadata::RandomizeNestedDispatchSelectionPath::
                      getNameStr()))
            path.print(stream);
          stream << '|';
          // The other parts of a selection follow from these.
          SmallVector<Attribute> selections;
          if (auto plans =
                  sim::get<sim::metadata::RandomizeNestedPlans>(alternative))
            for (auto plan : plans.getAsRange<sim::RandomNestedSelectionAttr>())
              selections.push_back(sim::RandomNestedSelectionAttr::get(
                  plan.getContext(), plan.getField(), plan.getPath(),
                  plan.getTarget(), ArrayAttr{}, ArrayAttr{}));
          if (!selections.empty())
            ArrayAttr::get(call.getContext(), selections).print(stream);
        }
        sharedPlans[key].push_back({alternative, unit.function, depth});
      }
    });
  }

  auto bindingPath = [](Attribute binding) -> StringRef {
    return TypeSwitch<Attribute, StringRef>(binding)
        .Case<sim::ArgumentBindingAttr, sim::DescriptorBindingAttr,
              sim::LocalBindingAttr, sim::ConstantBindingAttr>(
            [](auto value) { return value.getPath().getValue(); })
        .Default([](Attribute) { return StringRef{}; });
  };
  auto bindingMap = [&](sim::SimFuncOp function) {
    llvm::StringMap<Attribute> result;
    if (auto bindings = sim::get<sim::metadata::Bindings>(function))
      for (Attribute binding : bindings)
        if (StringRef path = bindingPath(binding); !path.empty())
          result[path] = binding;
    return result;
  };
  std::function<void(Attribute, bool, llvm::StringSet<> &, llvm::StringSet<> &,
                     const llvm::StringMap<Attribute> &)>
      collectPlanStrings;
  collectPlanStrings = [&](Attribute attribute, bool readContext,
                           llvm::StringSet<> &required,
                           llvm::StringSet<> &reads,
                           const llvm::StringMap<Attribute> &bindings) {
    if (auto string = dyn_cast<StringAttr>(attribute)) {
      StringRef value = string.getValue();
      if (bindings.contains(value))
        required.insert(value);
      if (readContext)
        reads.insert(value);
      return;
    }
    if (auto hook = dyn_cast<sim::RandomizeHookAttr>(attribute)) {
      if (ArrayAttr captures = hook.getCaptures())
        collectPlanStrings(captures, readContext, required, reads, bindings);
      if (ArrayAttr hookReads = hook.getReads())
        collectPlanStrings(hookReads, /*readContext=*/true, required, reads,
                           bindings);
      return;
    }
    if (auto callee = dyn_cast<sim::VirtualInterfaceCalleeAttr>(attribute)) {
      collectPlanStrings(callee.getCaptures(), readContext, required, reads,
                         bindings);
      collectPlanStrings(callee.getWrites(), readContext, required, reads,
                         bindings);
      collectPlanStrings(callee.getReads(), /*readContext=*/true, required,
                         reads, bindings);
      return;
    }
    if (auto dictionary = dyn_cast<DictionaryAttr>(attribute)) {
      for (NamedAttribute named : dictionary) {
        StringRef name = named.getName().strref();
        collectPlanStrings(named.getValue(),
                           readContext || name.contains("read"), required,
                           reads, bindings);
      }
      return;
    }
    attribute.walkImmediateSubElements(
        [&](Attribute element) {
          collectPlanStrings(element, readContext, required, reads, bindings);
        },
        [](Type) {});
  };

  OpBuilder helperBuilder = OpBuilder::atBlockEnd(&design.getBody().front());
  SmallVector<StringRef> planOrder;
  for (auto &entry : sharedPlans)
    planOrder.push_back(entry.getKey());
  llvm::sort(planOrder, [&](StringRef lhs, StringRef rhs) {
    auto maxDepth = [&](StringRef key) {
      return llvm::max_element(sharedPlans.find(key)->second,
                               [](const SharedRandomizeAlternative &lhs,
                                  const SharedRandomizeAlternative &rhs) {
                                 return lhs.depth < rhs.depth;
                               })
          ->depth;
    };
    unsigned lhsDepth = maxDepth(lhs);
    unsigned rhsDepth = maxDepth(rhs);
    return lhsDepth != rhsDepth ? lhsDepth > rhsDepth : lhs < rhs;
  });
  for (StringRef key : planOrder) {
    auto &entry = *sharedPlans.find(key);
    if (entry.second.size() < 2)
      continue;
    SharedRandomizeAlternative representative = entry.second.front();
    auto parentBindings = bindingMap(representative.parent);
    llvm::StringSet<> requiredPaths;
    llvm::StringSet<> readPaths;
    SmallVector<Operation *> children = getChildren(representative.call);
    auto receiverIndex =
        sim::get<sim::metadata::RandomReceiverIndex>(representative.call);
    if (!receiverIndex || receiverIndex.getValue().isNegative() ||
        receiverIndex.getValue().getActiveBits() > 64 ||
        receiverIndex.getValue().getZExtValue() >= children.size())
      continue;
    Operation *receiver = children[receiverIndex.getValue().getZExtValue()];
    representative.call->walk([&](Operation *nested) {
      if (nested == receiver)
        return WalkResult::skip();
      for (NamedAttribute named : nested->getAttrs()) {
        StringRef name = named.getName().strref();
        collectPlanStrings(named.getValue(), name.contains("read"),
                           requiredPaths, readPaths, parentBindings);
      }
      return WalkResult::advance();
    });
    // Frozen dispatch metadata may repeat the receiver's lexical path on the
    // plan operation itself. The helper's explicit class argument replaces
    // every such occurrence, so it is not a caller-local capture.
    receiver->walk([&](Operation *nested) {
      if (auto named = dyn_cast<semantic::SVNamedValueExpressionOp>(nested))
        requiredPaths.erase(named.getReferencedPath());
      else if (auto hierarchical =
                   dyn_cast<semantic::SVHierarchicalValueExpressionOp>(nested))
        requiredPaths.erase(hierarchical.getReferencedPath());
    });

    SmallVector<StringRef> orderedPaths;
    for (const auto &path : requiredPaths)
      orderedPaths.push_back(path.getKey());
    llvm::sort(orderedPaths);
    bool supported = true;
    for (StringRef path : orderedPaths) {
      Attribute binding = parentBindings.lookup(path);
      auto argument = dyn_cast_or_null<sim::ArgumentBindingAttr>(binding);
      if (isa_and_nonnull<sim::LocalBindingAttr>(binding) ||
          (argument && (argument.getKind() != sim::UnitArgumentKind::Direct ||
                        argument.getCopyOut()))) {
        supported = false;
        break;
      }
    }
    if (!supported)
      continue;

    // Every caller must expose the same capture ABI. Context descriptors and
    // constants need no explicit operand; direct captures must agree in type.
    for (SharedRandomizeAlternative &candidate : entry.second) {
      auto candidateBindings = bindingMap(candidate.parent);
      for (StringRef path : orderedPaths) {
        Attribute expected = parentBindings.lookup(path);
        Attribute actual = candidateBindings.lookup(path);
        if (!actual || actual.getTypeID() != expected.getTypeID()) {
          supported = false;
          break;
        }
        auto expectedArgument = dyn_cast<sim::ArgumentBindingAttr>(expected);
        auto actualArgument = dyn_cast<sim::ArgumentBindingAttr>(actual);
        if (!expectedArgument && actual != expected) {
          supported = false;
          break;
        }
        if (expectedArgument &&
            (candidate.parent.getFunctionType().getInput(
                 actualArgument.getArgument()) !=
                 representative.parent.getFunctionType().getInput(
                     expectedArgument.getArgument()) ||
             actualArgument.getKind() != expectedArgument.getKind() ||
             actualArgument.getCopyOut() != expectedArgument.getCopyOut() ||
             actualArgument.getLvalueNode() !=
                 expectedArgument.getLvalueNode() ||
             candidate.parent.getArgAttrDict(actualArgument.getArgument()) !=
                 representative.parent.getArgAttrDict(
                     expectedArgument.getArgument()))) {
          supported = false;
          break;
        }
      }
      if (!supported)
        break;
    }
    if (!supported)
      continue;

    auto planClass =
        sim::get<sim::metadata::RandomizePlanClass>(representative.call);
    FailureOr<Type> resultType = getNormalizedSemanticType(representative.call);
    if (!planClass || failed(resultType)) {
      invalid = true;
      break;
    }
    Type receiverType = sim::ClassHandleType::get(context, planClass);
    SmallVector<Type> inputs{sim::ContextType::get(context), receiverType};
    SmallVector<DictionaryAttr> argumentAttrs{
        captureMetadata(builder, sim::CaptureKind::Context),
        captureMetadata(builder, sim::CaptureKind::Formal)};
    SmallVector<Attribute> helperBindings;
    SmallVector<Attribute> capturePaths;
    for (StringRef path : orderedPaths) {
      Attribute binding = parentBindings.lookup(path);
      if (isa<sim::DescriptorBindingAttr, sim::ConstantBindingAttr>(binding)) {
        helperBindings.push_back(binding);
        continue;
      }
      auto argument = cast<sim::ArgumentBindingAttr>(binding);
      unsigned oldIndex = argument.getArgument();
      unsigned newIndex = inputs.size();
      inputs.push_back(
          representative.parent.getFunctionType().getInput(oldIndex));
      argumentAttrs.push_back(representative.parent.getArgAttrDict(oldIndex));
      helperBindings.push_back(sim::ArgumentBindingAttr::get(
          context, argument.getPath(), newIndex, argument.getKind(),
          /*copyOut=*/false, argument.getLvalueNode(), argument.getCopyIn()));
      capturePaths.push_back(builder.getStringAttr(path));
    }

    SmallVector<StringRef> orderedReads;
    for (const auto &path : readPaths)
      orderedReads.push_back(path.getKey());
    llvm::sort(orderedReads);
    SmallVector<Attribute> readCapturePaths;
    for (StringRef path : orderedReads)
      readCapturePaths.push_back(builder.getStringAttr(path));

    uint64_t keyID = stableCodeUnitID(key);
    std::string symbol = (Twine("__talos_randomize_plan_") +
                          planClass.getValue() + "_" + Twine(keyID))
                             .str();
    std::string hierarchy =
        (Twine("$randomize::") + planClass.getValue() + "::" + Twine(keyID))
            .str();
    uint64_t codeUnitID = stableCodeUnitID(hierarchy);
    sim::SimCodeUnitDeclOp::create(
        helperBuilder, getSemanticLocation(representative.call), codeUnitID,
        uint64_t{0}, sim::EntryKind::Function,
        helperBuilder.getStringAttr(hierarchy),
        helperBuilder.getStringAttr("shared object randomization plan"),
        UnitAttr{});
    SmallVector<NamedAttribute> attrs{
        sim::named<sim::metadata::Bindings>(
            helperBuilder.getArrayAttr(helperBindings)),
        helperBuilder.getNamedAttr("code_unit_id",
                                   helperBuilder.getI64IntegerAttr(codeUnitID)),
        sim::named<sim::metadata::ThisArgument>(
            helperBuilder.getI32IntegerAttr(1)),
        helperBuilder.getNamedAttr(
            "home_region",
            sim::EventRegionAttr::get(context, sim::EventRegion::Active)),
        helperBuilder.getNamedAttr("domain",
                                   sim::ExecutionDomainAttr::get(
                                       context, sim::ExecutionDomain::Design)),
        sim::named<sim::metadata::HierarchicalName>(
            helperBuilder.getStringAttr(hierarchy))};
    auto helper = sim::SimFuncOp::create(
        helperBuilder, getSemanticLocation(representative.call), symbol,
        FunctionType::get(context, inputs, {*resultType}),
        sim::EntryKind::Function, attrs, argumentAttrs);
    SymbolTable::setSymbolVisibility(helper, SymbolTable::Visibility::Private);
    OpBuilder bodyBuilder = OpBuilder::atBlockEnd(&helper.getBody().front());
    OperationState returnState(
        getSemanticLocation(representative.call),
        semantic::SVReturnStatementOp::getOperationName());
    returnState.addAttribute("node_id", helperBuilder.getI64IntegerAttr(
                                            representative.call.getNodeId()));
    returnState.addRegion();
    Operation *returnOp = bodyBuilder.create(returnState);
    returnOp->getRegion(0).emplaceBlock();
    OpBuilder returnBuilder =
        OpBuilder::atBlockEnd(&returnOp->getRegion(0).front());
    auto cloned = cast<semantic::SVCallExpressionOp>(
        returnBuilder.clone(*representative.call));
    sim::mark<sim::metadata::RandomizeHelperReceiver>(cloned);
    auto placeholder = UnrealizedConversionCastOp::create(
        bodyBuilder, getSemanticLocation(representative.call),
        TypeRange{*resultType}, ValueRange{});
    sim::mark<sim::metadata::Placeholder>(placeholder);
    sim::SimReturnOp::create(bodyBuilder,
                             getSemanticLocation(representative.call),
                             placeholder.getResults());

    FlatSymbolRefAttr helperRef =
        FlatSymbolRefAttr::get(context, helper.getSymName());
    ArrayAttr captures = helperBuilder.getArrayAttr(capturePaths);
    ArrayAttr reads = helperBuilder.getArrayAttr(readCapturePaths);
    for (SharedRandomizeAlternative &candidate : entry.second) {
      sim::set<sim::metadata::RandomizeHelper>(candidate.call, helperRef);
      sim::set<sim::metadata::RandomizeHelperCaptures>(candidate.call,
                                                       captures);
      sim::set<sim::metadata::RandomizeHelperReadCaptures>(candidate.call,
                                                           reads);
    }
  }
  if (invalid)
    return abort();

  for (PreparedUnit &unit : units)
    if (unit.function)
      unitFunctions[unit.source] = unit.function;

  // Slang omits an executable subroutine node for an implicit constructor.
  // Materialize that lifecycle edge explicitly so `new` without a declared
  // constructor still performs base construction and declaration-order
  // property initialization.
  for (semantic::SVClassTypeOp classType : classSources) {
    FlatSymbolRefAttr constructor =
        implicitConstructorSymbols.lookup(classType);
    if (!constructor)
      continue;
    Type receiverType = sim::ClassHandleType::get(
        context, FlatSymbolRefAttr::get(
                     context, classSymbols.lookup(classType).getValue()));
    SmallVector<Type> inputs{sim::ContextType::get(context), receiverType};
    SmallVector<DictionaryAttr> argAttrs{
        captureMetadata(builder, sim::CaptureKind::Context),
        captureMetadata(builder, sim::CaptureKind::Formal)};
    SmallVector<Attribute> bindings;
    for (const auto &capture : unitCaptures[classType]) {
      if (usesContextStorage(classType, capture)) {
        bindings.push_back(sim::DescriptorBindingAttr::get(
            context, builder.getStringAttr(capture.first), capture.second.id,
            sim::RefType::get(context, capture.second.type)));
        continue;
      }
      sim::CaptureKind captureKind = sim::CaptureKind::Storage;
      Type handleType;
      switch (capture.second.kind) {
      case DescriptorInfo::Kind::Storage:
        captureKind = sim::CaptureKind::Storage;
        handleType = sim::RefType::get(context, capture.second.type);
        break;
      case DescriptorInfo::Kind::Net:
        captureKind = sim::CaptureKind::Net;
        handleType = sim::NetType::get(context, capture.second.type);
        break;
      case DescriptorInfo::Kind::Driver:
        captureKind = sim::CaptureKind::Driver;
        handleType = sim::DriverType::get(context, capture.second.type);
        break;
      case DescriptorInfo::Kind::Event:
        captureKind = sim::CaptureKind::Event;
        handleType = sim::EventType::get(context);
        break;
      }
      unsigned argument = inputs.size();
      inputs.push_back(handleType);
      DictionaryAttr metadata =
          captureMetadata(builder, captureKind, capture.second.id);
      SmallVector<NamedAttribute> metadataAttrs(metadata.begin(),
                                                metadata.end());
      if (capture.second.kind == DescriptorInfo::Kind::Driver &&
          capture.second.delayedNet)
        metadataAttrs.push_back(
            sim::named<sim::metadata::DelayedNet>(builder.getUnitAttr()));
      if (capture.second.rootType &&
          (capture.second.viewOffset != 0 ||
           capture.second.rootType != capture.second.type)) {
        metadataAttrs.push_back(sim::named<sim::metadata::DescriptorRootType>(
            TypeAttr::get(capture.second.rootType)));
        metadataAttrs.push_back(sim::named<sim::metadata::DescriptorLow>(
            builder.getI64IntegerAttr(capture.second.viewOffset)));
        if (!capture.second.viewIndices.empty())
          metadataAttrs.push_back(sim::named<sim::metadata::DescriptorIndices>(
              builder.getDenseI64ArrayAttr(capture.second.viewIndices)));
        if (capture.second.aggregateViewType)
          metadataAttrs.push_back(
              sim::named<sim::metadata::DescriptorAggregateType>(
                  TypeAttr::get(capture.second.aggregateViewType)));
        if (capture.second.packedViewOffset != 0 ||
            capture.second.aggregateViewType != capture.second.type)
          metadataAttrs.push_back(
              sim::named<sim::metadata::DescriptorPackedLow>(
                  builder.getI64IntegerAttr(capture.second.packedViewOffset)));
      }
      argAttrs.push_back(builder.getDictionaryAttr(metadataAttrs));
      bindings.push_back(sim::ArgumentBindingAttr::get(
          context, builder.getStringAttr(capture.first), argument,
          sim::UnitArgumentKind::Direct, /*copyOut=*/false, IntegerAttr{},
          /*copyIn=*/true));
    }
    for (const PreparedConstant &constant : unitConstants[classType])
      bindings.push_back(sim::ConstantBindingAttr::get(
          context, builder.getStringAttr(constant.path), constant.value));
    FunctionType type = FunctionType::get(context, inputs, {});
    std::string hierarchy =
        (getHierarchyName(classType) + Twine("::new")).str();
    uint64_t codeUnitID = stableCodeUnitID(hierarchy);
    sim::SimCodeUnitDeclOp::create(
        builder, getSemanticLocation(classType), codeUnitID, uint64_t{0},
        sim::EntryKind::Function, builder.getStringAttr(hierarchy),
        builder.getStringAttr("implicit constructor"), builder.getUnitAttr());
    SmallVector<NamedAttribute> attrs{
        builder.getNamedAttr("code_unit_id",
                             builder.getI64IntegerAttr(codeUnitID)),
        sim::named<sim::metadata::ThisArgument>(builder.getI32IntegerAttr(1)),
        sim::named<sim::metadata::Constructor>(builder.getUnitAttr()),
        sim::named<sim::metadata::Bindings>(builder.getArrayAttr(bindings)),
        builder.getNamedAttr(
            "home_region",
            sim::EventRegionAttr::get(context, sim::EventRegion::Active)),
        builder.getNamedAttr("domain",
                             sim::ExecutionDomainAttr::get(
                                 context, sim::ExecutionDomain::Design)),
        sim::named<sim::metadata::HierarchicalName>(
            builder.getStringAttr(hierarchy))};
    sim::SimFuncOp function = sim::SimFuncOp::create(
        builder, getSemanticLocation(classType), constructor.getValue(), type,
        sim::EntryKind::Function, attrs, argAttrs);
    SymbolTable::setSymbolVisibility(function,
                                     SymbolTable::Visibility::Private);
    OpBuilder bodyBuilder = OpBuilder::atBlockEnd(&function.getBody().front());
    Value receiver = function.getBody().front().getArgument(1);
    llvm::StringMap<Value> captureValues;
    unsigned captureArgument = 2;
    for (const auto &capture : unitCaptures[classType]) {
      if (usesContextStorage(classType, capture))
        continue;
      captureValues[capture.first] =
          function.getBody().front().getArgument(captureArgument++);
    }

    if (std::optional<Type> baseType = classType.getBaseClass()) {
      auto baseHandle = dyn_cast<semantic::ClassHandleType>(*baseType);
      auto base = baseHandle ? semanticClasses.find(
                                   baseHandle.getClassName().getLeafReference())
                             : semanticClasses.end();
      FlatSymbolRefAttr baseConstructor =
          base == semanticClasses.end() ? FlatSymbolRefAttr{}
                                        : constructorSymbolFor(base->second);
      if (!baseConstructor) {
        emitError(getSemanticLocation(classType))
            << "implicit constructor cannot resolve its base constructor";
        invalid = true;
      } else {
        Type baseReceiverType = sim::ClassHandleType::get(
            context,
            FlatSymbolRefAttr::get(
                context, classSymbols.lookup(base->second).getValue()));
        semantic::SVCallExpressionOp baseCall;
        for (Operation *child : getChildren(classType)) {
          auto candidate = dyn_cast<semantic::SVCallExpressionOp>(child);
          Operation *target =
              candidate ? resolveDirectCallee(candidate) : nullptr;
          if (target &&
              directCalleeNames.lookup(target) == baseConstructor.getValue()) {
            baseCall = candidate;
            break;
          }
        }
        if (baseCall) {
          auto cloned =
              cast<semantic::SVCallExpressionOp>(bodyBuilder.clone(*baseCall));
          freezeCallContract(cloned);
          // An extends-clause constructor call is represented as an ordinary
          // semantic call. It still uses the current object as the base-class
          // receiver, just like an explicit super.new call.
          sim::mark<sim::metadata::ClassSuper>(cloned);
        } else if (semantic::SVSubroutineSymbolOp baseConstructorSource =
                       constructorSourceFor(base->second)) {
          SmallVector<Operation *> defaults;
          bool defaultsValid = true;
          for (Operation *member : getChildren(baseConstructorSource)) {
            auto formal = dyn_cast<semantic::SVFormalArgumentSymbolOp>(member);
            if (!formal)
              continue;
            SmallVector<Operation *> initializer = getChildren(formal);
            if (initializer.size() != 1) {
              emitError(getSemanticLocation(classType))
                  << "implicit constructor requires a default for every "
                     "base-constructor formal";
              invalid = true;
              defaultsValid = false;
              break;
            }
            defaults.push_back(initializer.front());
          }
          if (defaultsValid) {
            OperationState callState(
                getSemanticLocation(classType),
                semantic::SVCallExpressionOp::getOperationName());
            callState.addAttribute(
                "node_id", builder.getI64IntegerAttr(classType.getNodeId()));
            callState.addAttribute(
                "semantic_type",
                TypeAttr::get(semantic::VoidType::get(context)));
            callState.addAttribute("callee_name", builder.getStringAttr("new"));
            callState.addAttribute("is_system_call",
                                   builder.getBoolAttr(false));
            callState.addAttribute(
                "subroutine_kind",
                semantic::SVSubroutineKindAttr::get(
                    context, baseConstructorSource.getSubroutineKind()));
            callState.addAttribute("argument_count",
                                   builder.getI64IntegerAttr(defaults.size()));
            callState.addAttribute("has_this_class",
                                   builder.getBoolAttr(false));
            callState.addAttribute("is_super_class", builder.getBoolAttr(true));
            callState.addAttribute("has_output_arguments",
                                   builder.getBoolAttr(false));
            callState.addAttribute(
                "referenced_path",
                builder.getStringAttr(getHierarchyName(baseConstructorSource)));
            callState.addAttribute("has_iterator_expression",
                                   builder.getBoolAttr(false));
            callState.addAttribute("has_inline_constraints",
                                   builder.getBoolAttr(false));
            callState.addAttribute("constraint_restrictions",
                                   builder.getArrayAttr({}));
            SmallVector<int64_t> defaulted(defaults.size(), 1);
            callState.addAttribute("defaulted_arguments",
                                   builder.getDenseI64ArrayAttr(defaulted));
            callState.addRegion();
            auto call = cast<semantic::SVCallExpressionOp>(
                bodyBuilder.create(callState));
            call.getBody().emplaceBlock();
            OpBuilder argumentBuilder =
                OpBuilder::atBlockEnd(&call.getBody().front());
            for (Operation *argument : defaults)
              argumentBuilder.clone(*argument);
            freezeCallContract(call);
            sim::mark<sim::metadata::ClassSuper>(call);
          }
        } else {
          Value baseReceiver = sim::SimClassCastOp::create(
              bodyBuilder, getSemanticLocation(classType), baseReceiverType,
              receiver);
          SmallVector<Value> baseCaptures;
          Operation *baseCaptureSource =
              constructorCaptureSourceFor(base->second);
          for (const auto &capture : unitCaptures[baseCaptureSource]) {
            if (usesContextStorage(baseCaptureSource, capture))
              continue;
            Value value = captureValues.lookup(capture.first);
            if (!value) {
              emitError(getSemanticLocation(classType))
                  << "implicit constructor has no binding for base capture: "
                  << capture.first;
              invalid = true;
              break;
            }
            baseCaptures.push_back(value);
          }
          sim::SimClassDirectCallOp::create(
              bodyBuilder, getSemanticLocation(classType), TypeRange{},
              baseConstructor, baseReceiver, baseCaptures);
        }
      }
    }

    for (Operation *member : getChildren(classType)) {
      auto property = dyn_cast<semantic::SVClassPropertySymbolOp>(member);
      if (!property ||
          property.getLifetime() == semantic::SVVariableLifetime::Static ||
          classes.covergroupFieldStorageTypes.count(property))
        continue;
      SmallVector<Operation *> initializer = getChildren(property);
      if (initializer.empty()) {
        FailureOr<Type> type = queryNormalizedSemanticType(property);
        FlatSymbolRefAttr field = classFieldSymbols.lookup(property);
        if (succeeded(type) && field) {
          Value value = createDefaultValue(
              bodyBuilder, getSemanticLocation(property), *type);
          if (!value) {
            emitError(getSemanticLocation(property))
                << "class property has no default initialization value";
            invalid = true;
            continue;
          }
          auto receiverType = cast<sim::ClassHandleType>(receiver.getType());
          Type referenceType = sim::ManagedRefType::get(
              context, *type, receiverType.getClassName());
          Value reference = sim::SimClassFieldRefOp::create(
              bodyBuilder, getSemanticLocation(property), referenceType,
              receiver, field);
          auto store = sim::SimManagedStoreOp::create(
              bodyBuilder, getSemanticLocation(property), value, reference);
          UnitAttr marker = builder.getUnitAttr();
          markPreparedInitializer(value);
          sim::set<sim::metadata::PreparedInitializer>(
              reference.getDefiningOp(), marker);
          sim::set<sim::metadata::PreparedInitializer>(store, marker);
        }
        continue;
      }
      Operation *cloned = bodyBuilder.clone(*initializer.front());
      if (FlatSymbolRefAttr field = classFieldSymbols.lookup(property))
        sim::set<sim::metadata::InitializeField>(cloned, field);
    }
    function.walk([&](Operation *expression) {
      if (auto call = dyn_cast<semantic::SVCallExpressionOp>(expression))
        freezeCallContract(call);
      // Implicit constructor initializers are cloned after the ordinary unit
      // walk. Freeze their field and constant references as for method bodies.
      if (!isa<semantic::SVNamedValueExpressionOp,
               semantic::SVMemberAccessExpressionOp>(expression))
        return;
      auto reference =
          expression->getAttrOfType<SymbolRefAttr>("referenced_symbol");
      auto symbol = reference
                        ? semanticSymbols.find(reference.getLeafReference())
                        : semanticSymbols.end();
      if (symbol == semanticSymbols.end())
        return;
      if (isa<semantic::SVParameterSymbolOp, semantic::SVEnumValueSymbolOp,
              semantic::SVSpecparamSymbolOp>(symbol->second))
        copyConstantSymbolValue(expression, symbol->second);
      auto property =
          dyn_cast<semantic::SVClassPropertySymbolOp>(symbol->second);
      if (!property ||
          property.getLifetime() == semantic::SVVariableLifetime::Static)
        return;
      if (FlatSymbolRefAttr field = classFieldSymbols.lookup(property)) {
        sim::set<sim::metadata::ClassField>(expression, field);
        if (Type storageType =
                classes.covergroupFieldStorageTypes.lookup(property))
          cov::set<cov::FieldStorageType>(expression,
                                          TypeAttr::get(storageType));
      }
    });
    sim::SimReturnOp::create(bodyBuilder, getSemanticLocation(classType),
                             ValueRange{});
  }
  if (invalid)
    return abort();

  for (semantic::SVClassTypeOp classType : classSources) {
    for (Operation *child : getChildren(classType)) {
      auto method = getClassMethod(child);
      if (!method || method.getIsBuiltin().value_or(false))
        continue;
      bool isPure = method.getIsPure().value_or(false);
      sim::SimFuncOp typedImplementation = unitFunctions.lookup(method);
      if (!typedImplementation && !isPure) {
        method.emitError("concrete class method has no executable code unit");
        invalid = true;
        continue;
      }
      FlatSymbolRefAttr methodSymbol = classMethodSymbols.lookup(method);
      if (!methodSymbol) {
        method.emitError("class method has no frozen descriptor symbol");
        invalid = true;
        continue;
      }
      bool isVirtual = method.getIsVirtual().value_or(false);
      IntegerAttr slot =
          isVirtual
              ? builder.getI64IntegerAttr(virtualMethodSlots.lookup(method))
              : IntegerAttr{};
      IntegerAttr signatureID =
          isVirtual ? builder.getI64IntegerAttr(
                          virtualMethodSignatures.lookup(method))
                    : IntegerAttr{};
      IntegerAttr interfaceOrdinal =
          classType.getIsInterface() && isVirtual
              ? builder.getI64IntegerAttr(
                    classes.interfaceMethodOrdinals.lookup(method))
              : IntegerAttr{};
      sim::SimFuncOp implementation =
          isPure ? sim::SimFuncOp{} : typedImplementation;
      FlatSymbolRefAttr implementationRef =
          implementation
              ? FlatSymbolRefAttr::get(context, implementation.getSymName())
              : FlatSymbolRefAttr{};
      Type functionType = typedImplementation
                              ? Type(typedImplementation.getFunctionType())
                              : Type(FunctionType::get(context, {}, {}));
      sim::SimClassMethodDeclOp declaration = sim::SimClassMethodDeclOp::create(
          builder, getSemanticLocation(method),
          builder.getStringAttr(methodSymbol.getValue()),
          FlatSymbolRefAttr::get(context,
                                 classSymbols.lookup(classType).getValue()),
          TypeAttr::get(functionType), slot, signatureID, interfaceOrdinal,
          implementationRef, builder.getBoolAttr(isVirtual),
          builder.getBoolAttr(isPure),
          builder.getBoolAttr(method.getIsStatic().value_or(false)),
          builder.getBoolAttr(method.getSubroutineKind() ==
                              semantic::SVSubroutineKind::Task),
          builder.getBoolAttr(method.getIsFinal().value_or(false)),
          builder.getStringAttr(getDebugName(method)));
      // Class methods are internal to the closed elaborated design. Direct
      // calls name their descriptor explicitly; virtual calls receive the
      // complete compatible target set below. This lets ordinary symbol DCE
      // discard unused method families before per-function lowering.
      SymbolTable::setSymbolVisibility(declaration,
                                       SymbolTable::Visibility::Private);
      // IEEE 1800-2023 8.6/8.20: direct calls keep the selected declaration
      // even after normalization to simulation.call. This private symbol
      // cycle does not keep an unreachable method alive, but lets bytecode
      // later request its exact native entry without retaining every method.
      if (implementation)
        sim::set<sim::metadata::ClassMethod>(
            implementation,
            FlatSymbolRefAttr::get(context, declaration.getSymName()));
    }
  }
  if (invalid)
    return abort();
}

} // namespace talos::simlowering
