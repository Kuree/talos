#ifndef TALOS_DIALECT_UPF_OPS_TD
#define TALOS_DIALECT_UPF_OPS_TD
include "talos/Dialect/UPF/UPFDialect.td"
include "talos/Dialect/UPF/UPFAttrs.td"
include "talos/Dialect/Simulation/SimulationTypes.td"
include "talos/Dialect/Simulation/SimulationResources.td"
include "mlir/IR/OpBase.td"
include "mlir/IR/SymbolInterfaces.td"
include "mlir/Interfaces/SideEffectInterfaces.td"
include "mlir/Interfaces/InferTypeOpInterface.td"
def UPFSupplyVariationOp : Op<UPFDialect, "supply_variation", [
    DeclareOpInterfaceMethods<SymbolUserOpInterface>]> {
  let summary = "voltage variation factors for a resolved supply root";
  let arguments = (ins FlatSymbolRefAttr:$supply, F64Attr:$low, F64Attr:$high);
  let assemblyFormat = "$supply `range` $low `,` $high attr-dict";
  let hasVerifier = 1;
}
def UPFSupplyCorrelationOp : Op<UPFDialect, "supply_correlation", [
    DeclareOpInterfaceMethods<SymbolUserOpInterface>]> {
  let summary = "analysis correlation of supply voltage ranges";
  let arguments = (ins FlatSymbolRefArrayAttr:$supplies);
  let assemblyFormat = "$supplies attr-dict";
  let hasVerifier = 1;
}
def UPFSetPowerStateOp : Op<UPFDialect, "set_power_state", [
  MemoryEffects<[MemRead<SimStorageResource>, MemWrite<SimStorageResource>,
                 MemRead<SimHeapResource>, MemWrite<SimIOResource>,
                 MemWrite<SimSchedulerResource>]>
]> {
  let summary = "request a named power state in the elaborated UPF model";
  let description = [{
    IEEE 1801-2018 9.3.1 and 11.2.3.3.9: resolve both names and plan the
    physical writes and deferred state selection before target-independent
    reduction to simulation storage operations.
  }];
  let arguments = (ins SimContextType:$execution_context, SimStringType:$object,
                       SimStringType:$state);
  let results = (outs I1:$success);
  let assemblyFormat = "$execution_context $object `state` $state attr-dict";
}
def UPFReplayOp : Op<UPFDialect, "replay", [
    DeclareOpInterfaceMethods<SymbolUserOpInterface>]> {
  let summary = "selection and controlling domain for initial-block replay";
  let description = [{
    Scoped source selectors are evaluated against the resolved HDL instances
    and physical power-domain extents. A controller is optional and defaults
    to the owning domain of each selected executable initial block.
  }];
  let arguments = (ins OptionalAttr<UPFReplaySelectorArrayAttr>:$elements,
      UPFReplaySelectorArrayAttr:$excluded,
      OptionalAttr<FlatSymbolRefAttr>:$domain,
      OptionalAttr<FlatSymbolRefAttr>:$controller,
      DefaultValuedAttr<BoolAttr, "true">:$transitive,
      OptionalAttr<StrAttr>:$model);
  let assemblyFormat = "prop-dict attr-dict";
  let hasVerifier = 1;
}
def UPFStateGroupOp : Op<UPFDialect, "state_group", [Symbol,
    DeclareOpInterfaceMethods<SymbolUserOpInterface>]> {
  let summary = "scoped catalog of states on a group or domain (IEEE 1801-2018 6.5)";
  let arguments = (ins SymbolNameAttr:$sym_name, UPFGroupStateArrayAttr:$states,
      DefaultValuedAttr<BoolAttr, "false">:$complete,
      OptionalAttr<FlatSymbolRefAttr>:$domain);
  let assemblyFormat = "$sym_name $states prop-dict attr-dict";
  let hasVerifier = 1;
}
def UPFStateTransitionsOp : Op<UPFDialect, "state_transitions", [
    DeclareOpInterfaceMethods<SymbolUserOpInterface>]> {
  let summary = "named transitions for a power-state catalog";
  let arguments = (ins FlatSymbolRefAttr:$object,
      UPFStateTransitionArrayAttr:$transitions,
      DefaultValuedAttr<BoolAttr, "false">:$complete);
  let assemblyFormat = "$object $transitions prop-dict attr-dict";
  let hasVerifier = 1;
}
def UPFSupplyEquivalenceOp : Op<UPFDialect, "equivalent", [
    DeclareOpInterfaceMethods<SymbolUserOpInterface>]> {
  let summary = "declared supply equivalence and substitution constraints";
  let description = [{
    Records a supply equivalence or substitution constraint on a list of supply
    roots or supply sets (IEEE 1801-2018 6.44). Electrical declarations merge
    physical rails; interchangeable declarations keep distinct rails and
    policies. Functional declarations keep distinct rails and forbid replacing
    one listed object with another at the original object granularity.
  }];
  let arguments = (ins FlatSymbolRefArrayAttr:$objects,
      UPFSupplyEquivalenceKind:$kind);
  let assemblyFormat = "$objects `kind` $kind attr-dict";
  let hasVerifier = 1;
}
def UPFContextsOp : Op<UPFDialect, "contexts", []> {
  let summary = "design-top contexts visited by UPF source execution";
  let description = [{
    Records standalone block boundaries separately from navigation scopes,
    since port supply assumptions differ inside and outside those contexts.
  }];
  let arguments = (ins StrArrayAttr:$roots);
  let assemblyFormat = "$roots attr-dict";
  let hasVerifier = 1;
}
def UPFAssertionControlOp : Op<UPFDialect, "assertion_control", []> {
  let summary = "control an assertion as its UPF condition changes";
  let arguments = (ins StrAttr:$scope,
      OptionalAttr<StrArrayAttr>:$elements, StrArrayAttr:$excluded,
      OptionalAttr<FlatSymbolRefAttr>:$domain,
      OptionalAttr<FlatSymbolRefAttr>:$controlling_domain,
      OptionalAttr<UPFExpressionAttr>:$condition,
      StrAttr:$kind, BoolAttr:$transitive,
      OptionalAttr<UPFAssertionTargetArrayAttr>:$targets);
  let assemblyFormat = "$scope $kind prop-dict attr-dict";
  let hasVerifier = 1;
}
def UPFHierarchyOp : Op<UPFDialect, "hierarchy", []> {
  let summary = "HDL instance and generate hierarchy for UPF selection";
  let description = [{
    Preserves parent links of active instances and generate scopes so UPF
    selection, traversal, and selector precedence stay intact even when
    simulation reflection elides lexical generate scopes.
  }];
  let arguments = (ins ArrayAttr:$scopes);
  let assemblyFormat = "$scopes attr-dict";
  let hasVerifier = 1;
}
def UPFRetentionElementsOp : Op<UPFDialect, "retention_elements", [Symbol]> {
  let summary = "named collective-state constraint (IEEE 1801-2018 6.51)";
  let description = [{
    Preserves the declaration scope, HDL selectors, and filters for a named
    retention-elements list. A retention strategy can reference this symbol
    without expanding implied registers early; membership and coverage resolve
    against physical state and domain extents during UPF elaboration.
  }];
  let arguments = (ins SymbolNameAttr:$sym_name, StrAttr:$scope,
      ArrayAttr:$elements, ArrayAttr:$excluded,
      OptionalAttr<UPFRetentionFilter>:$applies_to,
      DefaultValuedAttr<UPFRetentionPurpose, "::talos::upf::RetentionPurpose::Required">:$purpose,
      DefaultValuedAttr<BoolAttr, "true">:$transitive);
  let assemblyFormat = "$sym_name `scope` $scope `elements` $elements prop-dict attr-dict";
  let hasVerifier = 1;
}
def UPFModelAttributesOp : Op<UPFDialect, "model_attributes", []> {
  let summary = "source model attribute association and UPF declaration context";
  let description = [{
    Records an immediate model attribute association before UPF elaboration.
    Resolved object properties are stored in `upf.design_attributes`; this
    operation is not reapplied against later hierarchy or macro classifications.
  }];
  let arguments = (ins StrAttr:$model, DictionaryAttr:$upf_properties,
      StrAttr:$scope, StrAttr:$top);
  let assemblyFormat = "$model `properties` $upf_properties `scope` $scope `top` $top attr-dict";
  let hasVerifier = 1;
}
def UPFDesignAttributesOp : Op<UPFDialect, "design_attributes", []> {
  let summary = "resolved HDL object attributes used by UPF selection";
  let description = [{
    Records an object's retention requirement and leaf boundary after resolving
    model and instance attribute precedence. Filtering precedes projection to
    the object's implied state; attributes do not inherit into child instances.
  }];
  let arguments = (ins UPFRetentionElementAttr:$element,
      OptionalAttr<UPFRetentionPurpose>:$retention,
      DefaultValuedAttr<BoolAttr, "false">:$hard_macro,
      DefaultValuedAttr<BoolAttr, "false">:$soft_macro,
      OptionalAttr<DictionaryAttr>:$upf_properties,
      OptionalAttr<StrAttr>:$scope,
      OptionalAttr<StrAttr>:$top);
  let assemblyFormat = "$element prop-dict attr-dict";
  let hasVerifier = 1;
}
def UPFPortAttributesOp : Op<UPFDialect, "port_attributes", [
    DeclareOpInterfaceMethods<SymbolUserOpInterface>]> {
  let summary = "resolved per-property attributes on a logical port window";
  let description = [{
    Identifies a declared port independently of aliased storage. Offsets are
    logical packed bits of that port before adding its low bit offset; a zero
    `source_width` denotes an opaque whole port. `model` names an
    uninstantiated model port, and `scope`/`top` record terminal authority for
    driver and receiver supply assumptions. Retains explicit property values,
    including `FALSE`.
  }];
  let arguments = (ins StrAttr:$port, I64Attr:$offset, I64Attr:$width,
      I64Attr:$source_width, DictionaryAttr:$upf_properties,
      StrAttr:$scope, StrAttr:$top,
      OptionalAttr<StrAttr>:$model,
      OptionalAttr<FlatSymbolRefAttr>:$driver_supply,
      OptionalAttr<FlatSymbolRefAttr>:$receiver_supply);
  let assemblyFormat = "$port `at` $offset `width` $width `of` $source_width `properties` $upf_properties `scope` $scope `top` $top prop-dict attr-dict";
  let hasVerifier = 1;
}
def UPFPortBindingOp : Op<UPFDialect, "port_binding", []> {
  let summary = "formal-port to connection actor binding";
  let description = [{
    Binds a port's child scope and formal ordinal to its original code-unit ID,
    since output connection actors execute in the parent scope.
  }];
  let arguments = (ins I64Attr:$scope, I64Attr:$ordinal, I64Attr:$actor,
      DefaultValuedAttr<BoolAttr, "false">:$opaque);
  let assemblyFormat = "`scope` $scope `ordinal` $ordinal `actor` $actor prop-dict attr-dict";
}
def UPFPortValueOp : Op<UPFDialect, "port_value", [Pure, SameOperandsAndResultType]> {
  let summary = "published value of a logical output port connection";
  let description = [{
    Marks the converted formal value before evaluating its actual lvalue so
    isolation rewrites the port value rather than unrelated writes in the actor.
    Removed before scheduling.
  }];
  let arguments = (ins AnyType:$input, I64Attr:$actor);
  let results = (outs AnyType:$result);
  let assemblyFormat = "$input `actor` $actor attr-dict `:` type($input)";
}
def UPFSupplyOp : Op<UPFDialect, "supply", [Symbol]> {
  let summary = "one shared root supply value and its absolute handle aliases";
  let description = [{
    Declares one supply root shared by all entries in `names`, which must be
    unique absolute handle names. `initial_value` packs the supply state into
    bits 1:0 and signed 32-bit microvolts into bits 33:2. `writable` identifies
    externally controlled roots. An `always_on` root is protected from writes
    and starts FULL_ON.
  }];
  let arguments = (ins SymbolNameAttr:$sym_name, StrArrayAttr:$names,
      BoolAttr:$writable, DefaultValuedAttr<I64Attr, "0">:$initial_value,
      DefaultValuedAttr<BoolAttr, "false">:$always_on,
      OptionalAttr<StrAttr>:$hdl_object);
  let assemblyFormat = "$sym_name `names` $names `writable` `=` $writable prop-dict attr-dict";
  let hasVerifier = 1;
}
def UPFHDLSupplyInputOp : Op<UPFDialect, "hdl_supply_input", [
    DeclareOpInterfaceMethods<SymbolUserOpInterface>]> {
  let summary = "directional HDL input supplied by one resolved UPF root";
  let arguments = (ins FlatSymbolRefAttr:$supply, StrAttr:$port);
  let assemblyFormat = "$supply `to` $port attr-dict";
  let hasVerifier = 1;
}
def UPFSupplySetOp : Op<UPFDialect, "supply_set", [Symbol,
    DeclareOpInterfaceMethods<SymbolUserOpInterface>]> {
  let summary = "supply-set identity with resolved function roots and requirements";
  let description = [{
    Maps all six standard supply functions to `upf.supply` roots. `required`
    records the subset used by the resolved intent. Associated sets retain
    distinct identities while sharing corresponding function roots and
    required functions, with reciprocal association links.

    Optional power states retain typed predicates and simulation states.
    Strategy-local handles also identify their owning domain and strategy;
    a binding names an associated supplier. `materialized_functions`
    distinguishes bound or abstract functions from unused placeholders and
    includes all required functions; when omitted, only `required` roles are
    populated.
  }];
  let arguments = (ins SymbolNameAttr:$sym_name, DictionaryAttr:$functions,
      StrArrayAttr:$required, OptionalAttr<UPFPowerStateArrayAttr>:$states,
      OptionalAttr<FlatSymbolRefArrayAttr>:$associated,
      OptionalAttr<FlatSymbolRefAttr>:$owner,
      DefaultValuedAttr<BoolAttr, "false">:$complete,
      OptionalAttr<StrAttr>:$strategy,
      OptionalAttr<FlatSymbolRefAttr>:$binding,
      OptionalAttr<StrArrayAttr>:$materialized_functions);
  let assemblyFormat = "$sym_name `functions` $functions `required` $required prop-dict attr-dict";
  let hasVerifier = 1;
  let extraClassDeclaration = [{
    /// Actual bound/abstract identities, independently of usage requirements.
    /// Legacy raw fields outside `required` may be unpopulated placeholders.
    ::mlir::ArrayAttr getPopulatedFunctions();
  }];
}
def UPFDomainOp : Op<UPFDialect, "domain", [Symbol,
    DeclareOpInterfaceMethods<SymbolUserOpInterface>]> {
  let summary = "resolved power domain with supply roots and optional switch";
  let description = [{
    Identifies the HDL elements governed by a power domain and its resolved
    power, ground, input, and primary supply bindings. Named switch conditions
    distinguish on, partial, off, and error states. Isolation attributes retain
    the control polarity, clamp value, and supply-comparison policy; retention
    attributes retain resolved selectors, control events, and strategy supply
    handles for UPF lowering.

    Aggregate selectors are preserved independently of the derived `extent`.
    An atomic domain protects its normalized extent against later partitioning;
    explicit exclusions can leave holes for other domains.

    `anonymous_parent` identifies a compiler-derived hard-macro domain. It
    shares the parent's primary supply and policies while owning a distinct
    extent without inheriting strategies or switches. Even a private domain has
    semantic effects when its symbol is unused, so symbol DCE does not discard
    it.
  }];
  let arguments = (ins SymbolNameAttr:$sym_name, StrArrayAttr:$elements,
      FlatSymbolRefAttr:$power, OptionalAttr<FlatSymbolRefAttr>:$ground,
      OptionalAttr<FlatSymbolRefAttr>:$input,
      OptionalAttr<FlatSymbolRefAttr>:$primary,
      OptionalAttr<FlatSymbolRefArrayAttr>:$policies,
      UPFSwitchStateArrayAttr:$on, OptionalAttr<UPFSwitchStateArrayAttr>:$partial,
      OptionalAttr<UPFSwitchStateAttr>:$off,
      OptionalAttr<UPFSwitchStateArrayAttr>:$errors,
      OptionalAttr<StrAttr>:$isolation_control,
      DefaultValuedAttr<BoolAttr, "true">:$isolation_high,
      DefaultValuedAttr<I64Attr, "0">:$clamp,
      OptionalAttr<UPFRetentionArrayAttr>:$retentions,
      OptionalAttr<StrAttr>:$isolation_name,
      // IEEE 1801 6.45: omitted/bare is TRUE; FALSE removes only the
      // driver/receiver supply comparison from isolation's port filters.
      DefaultValuedAttr<BoolAttr, "true">:$isolation_diff_supply_only,
      OptionalAttr<StrArrayAttr>:$excluded_elements,
      OptionalAttr<UPFDomainExtentAttr>:$extent,
      DefaultValuedAttr<BoolAttr, "false">:$atomic,
      // Source authority for parent isolation placement across macro bounds.
      OptionalAttr<StrAttr>:$isolation_top,
      // Derived 6.20 ownership. Shares the physical parent's exact primary
      // supply and policies, without copying its strategies or switch.
      OptionalAttr<FlatSymbolRefAttr>:$anonymous_parent,
      DefaultValuedAttr<BoolAttr, "true">:$isolation_use_functional_equivalence,
      OptionalAttr<UnitAttr>:$isolation_latch_clamp,
      OptionalAttr<FlatSymbolRefArrayAttr>:$isolation_supplies,
      OptionalAttr<LocationAttr>:$switch_location,
      OptionalAttr<DictionaryAttr>:$switch_inputs,
      OptionalAttr<FlatSymbolRefAttr>:$switch_supply,
      OptionalAttr<UPFSwitchAcknowledgmentArrayAttr>:$acknowledgments,
      OptionalAttr<UPFIsolationStrategyArrayAttr>:$isolation_strategies,
      OptionalAttr<UPFRepeaterStrategyArrayAttr>:$repeater_strategies);
  let assemblyFormat = "$sym_name `elements` $elements `power` $power `on` $on prop-dict attr-dict";
  let hasVerifier = 1;
  let extraClassDeclaration = [{
    /// Membership after global extent resolution, or in the local effective
    /// element list when no resolved extent has been attached yet.
    bool containsPath(::llvm::StringRef path);
    bool canDiscardOnUseEmpty() { return false; }
  }];
}
def UPFCompositeDomainOp : Op<UPFDialect, "composite_domain", [Symbol,
    DeclareOpInterfaceMethods<SymbolUserOpInterface>]> {
  let summary = "power-domain container without a physical extent (IEEE 1801-2018 6.16)";
  let description = [{
    Retains composite identity, child domain references and a primary supply
    handle after compiler-time composition. Supplied primaries must be
    electrically equivalent or functionally equivalent and interchangeable.
    Unbound primary functions receive a resolved representative, while supplied
    interchangeable rails remain distinct. Global topology and equivalence are
    checked by UPF normalization before physical lowering. The
    container owns no HDL processes or corruption monitor. Its local primary
    state catalog does not become a subdomain's simulation policy.
  }];
  let arguments = (ins SymbolNameAttr:$sym_name,
      FlatSymbolRefArrayAttr:$subdomains, FlatSymbolRefAttr:$primary);
  let assemblyFormat = "$sym_name `subdomains` $subdomains `primary` $primary attr-dict";
  let hasVerifier = 1;
}
#endif
