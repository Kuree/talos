#ifndef TALOS_DIALECT_UPF_ATTRS_TD
#define TALOS_DIALECT_UPF_ATTRS_TD
include "talos/Dialect/UPF/UPFDialect.td"
include "talos/Dialect/UPF/UPFEnums.td"
include "mlir/IR/AttrTypeBase.td"
include "mlir/IR/BuiltinAttributes.td"
class UPFAttr<string name, string attrMnemonic> : AttrDef<UPFDialect, name> {
  let mnemonic = attrMnemonic;
}
def UPFDomainExtentAttr : UPFAttr<"DomainExtent", "extent"> {
  let summary = "resolved power-domain ownership boundaries (1801 4.4.2/5.7.2/5.9)";
  let description = [{
    Inclusive instance roots and exclusive subtree roots describe the resolved
    extent. The most specific boundary determines membership. Nested inclusive
    roots can re-enter the domain below an exclusion, forming a donut domain.
    These boundaries are derived from all domains together; raw aggregate
    selectors remain on the domain operation for subsequent resolution.
  }];
  let parameters = (ins "::mlir::ArrayAttr":$included,
      "::mlir::ArrayAttr":$excluded);
  let assemblyFormat = "`<` struct(params) `>`";
  let genVerifyDecl = 1;
}
def UPFPartialOnTranslationAttr : UPFAttr<"PartialOnTranslation", "partial_on_translation"> {
  let summary = "global PARTIAL_ON interpretation (IEEE 1801 6.47)";
  let parameters = (ins EnumParameter<UPFPartialOnTranslation>:$value);
  let assemblyFormat = "`<` $value `>`";
  let genVerifyDecl = 1;
}
def UPFExpressionTokenAttr : UPFAttr<"ExpressionToken", "token"> {
  let summary = "resolved operand or operator in a UPF Boolean expression";
  // IEEE 1801 5.4: sourceWidth identifies the whole HDL object; width
  // and offset describe the selected packed part before context sizing.
  let parameters = (ins EnumParameter<UPFExpressionOpcode>:$opcode,
      OptionalParameter<"::mlir::StringAttr">:$control,
      OptionalParameter<"::mlir::IntegerAttr">:$value,
      OptionalParameter<"::mlir::IntegerAttr">:$unknown,
      DefaultValuedParameter<"bool", "false">:$isSigned,
      DefaultValuedParameter<"bool", "false">:$fill,
      DefaultValuedParameter<"unsigned", "1">:$width,
      DefaultValuedParameter<"unsigned", "1">:$sourceWidth,
      DefaultValuedParameter<"unsigned", "0">:$offset);
  let assemblyFormat = "`<` struct(params) `>`";
  let genVerifyDecl = 1;
}
def UPFExpressionAttr : UPFAttr<"Expression", "expression"> {
  let summary = "bounded typed postfix UPF Boolean expression (1801 5.4)";
  let parameters = (ins "::mlir::ArrayAttr":$tokens);
  let assemblyFormat = "`<` $tokens `>`";
  let genVerifyDecl = 1;
}
def UPFAssertionTargetAttr : UPFAttr<"AssertionTarget", "assertion_target"> {
  let summary = "executable assertion identity and optional controlling domain";
  let parameters = (ins "uint64_t":$id,
      OptionalParameter<"::mlir::FlatSymbolRefAttr">:$domain);
  let assemblyFormat = "`<` struct(params) `>`";
}
def UPFAssertionTargetArrayAttr
    : TypedArrayAttrBase<UPFAssertionTargetAttr, "UPF assertion targets">;
def UPFStateReferenceAttr : UPFAttr<"StateReference", "state_reference"> {
  let summary = "active power state of a resolved UPF object (1801 6.5.2)";
  let parameters = (ins "::mlir::FlatSymbolRefAttr":$object,
      "::mlir::StringAttr":$state);
  let assemblyFormat = "`<` $object `,` $state `>`";
  let genVerifyDecl = 1;
}
def UPFStateLogicAttr : UPFAttr<"StateLogic", "state_logic"> {
  let summary = "postfix power-state predicate with HDL and state operands";
  let parameters = (ins "::mlir::ArrayAttr":$tokens);
  let assemblyFormat = "`<` $tokens `>`";
  let genVerifyDecl = 1;
}
def UPFGroupStateAttr : UPFAttr<"GroupState", "group_state"> {
  let summary = "named power state of a group (1801 6.21)";
  let parameters = (ins "::mlir::StringAttr":$name,
      OptionalParameter<"::talos::upf::StateLogicAttr">:$condition,
      DefaultValuedParameter<"bool", "false">:$illegal,
      OptionalParameter<"::mlir::StringAttr">:$abstractState);
  let assemblyFormat = "`<` struct(params) `>`";
  let genVerifyDecl = 1;
}
def UPFGroupStateArrayAttr : TypedArrayAttrBase<UPFGroupStateAttr,
    "UPF power-state group rows">;
def UPFReplaySelectorAttr : UPFAttr<"ReplaySelector", "replay_selector"> {
  let summary = "an HDL instance or named initial block selected for replay";
  let parameters = (ins OptionalParameter<"::mlir::StringAttr">:$instance,
      OptionalParameter<"::mlir::StringAttr">:$process);
  let assemblyFormat = "`<` struct(params) `>`";
  let genVerifyDecl = 1;
}
def UPFReplaySelectorArrayAttr : TypedArrayAttrBase<UPFReplaySelectorAttr,
    "UPF replay selection list">;
def UPFRetentionElementAttr : UPFAttr<"RetentionElement", "retention_element"> {
  let summary = "resolved retention selector with precedence provenance (1801 5.7.3)";
  let parameters = (ins "::mlir::StringAttr":$path,
      EnumParameter<UPFRetentionElementKind>:$kind);
  let assemblyFormat = "`<` struct(params) `>`";
  let genVerifyDecl = 1;
}
def UPFHierarchyScopeAttr : UPFAttr<"HierarchyScope", "hierarchy_scope"> {
  let summary = "semantic HDL instance or generate scope before inventory elision";
  let parameters = (ins "::mlir::StringAttr":$path,
      "::mlir::StringAttr":$parent, "bool":$instance);
  let assemblyFormat = "`<` struct(params) `>`";
  let genVerifyDecl = 1;
}
def UPFRetentionTriggerAttr : UPFAttr<"RetentionTrigger", "retention_trigger"> {
  // 6.50: high/low describe an asserted level, with the event at its trailing
  // edge. Preserve that distinction for write priority and event lowering.
  let parameters = (ins UPFExpressionTokenAttr:$control,
      EnumParameter<UPFRetentionTriggerKind>:$kind);
  let assemblyFormat = "`<` struct(params) `>`";
  let genVerifyDecl = 1;
}
def UPFRetentionAttr : UPFAttr<"Retention", "retention"> {
  let summary = "resolved retention strategy (1801 6.50/9.7)";
  // 8.3.2: combine explicit updates before supplying defaults. domainDefault
  // means no -elements was supplied, including during any -update call.
  let parameters = (ins "::mlir::StringAttr":$name,
      "::mlir::StringAttr":$scope, "::mlir::ArrayAttr":$elements,
      "::mlir::ArrayAttr":$excluded,
      "::mlir::FlatSymbolRefAttr":$retentionSupply,
      "::mlir::FlatSymbolRefAttr":$primarySupply,
      DefaultValuedParameter<"bool", "false">:$domainDefault,
      DefaultValuedParameter<"bool", "false">:$noRetention,
      OptionalParameter<"::talos::upf::RetentionTriggerAttr">:$save,
      OptionalParameter<"::talos::upf::RetentionTriggerAttr">:$restore,
      OptionalParameter<"::talos::upf::ExpressionAttr">:$saveCondition,
      OptionalParameter<"::talos::upf::ExpressionAttr">:$restoreCondition,
      OptionalParameter<"::talos::upf::ExpressionAttr">:$condition,
      OptionalParameter<"::mlir::LocationAttr">:$declaration,
      // 6.50: only the output driver moves to the retention supply. The
      // normal-mode storage input remains powered by the primary supply.
      DefaultValuedParameter<"bool", "false">:$useRetentionAsPrimary,
      // 6.50: normalize explicit positive/negative parameter spellings only
      // after all command updates have been combined. Both default to true.
      DefaultValuedParameter<"bool", "true">:$retentionSupplyCorrupt,
      DefaultValuedParameter<"bool", "true">:$saveRestoreCorrupt,
      // UPF context authority differs from navigation's current scope.
      OptionalParameter<"::mlir::StringAttr">:$top);
  let assemblyFormat = "`<` struct(params) `>`";
  let genVerifyDecl = 1;
}
def UPFRetentionArrayAttr
    : TypedArrayAttrBase<UPFRetentionAttr, "UPF retention strategy array"> {
  let constBuilderCall = "$_builder.getArrayAttr($0)";
}
def UPFSwitchStateAttr : UPFAttr<"SwitchState", "state"> {
  let summary = "named abstract power-switch condition (1801 6.22)";
  let parameters = (ins "::mlir::StringAttr":$name, UPFExpressionAttr:$condition,
      OptionalParameter<"::mlir::StringAttr">:$inputPort);
  let assemblyFormat = "`<` struct(params) `>`";
  let genVerifyDecl = 1;
}
def UPFSwitchStateArrayAttr
    : TypedArrayAttrBase<UPFSwitchStateAttr, "UPF switch-state array"> {
  let constBuilderCall = "$_builder.getArrayAttr($0)";
}
def UPFSwitchAcknowledgmentAttr : UPFAttr<"SwitchAcknowledgment", "acknowledgment"> {
  let summary = "switch acknowledgment port, Boolean value and inertial delay";
  let parameters = (ins "::mlir::StringAttr":$name, UPFExpressionAttr:$expression,
      OptionalParameter<"::mlir::StringAttr">:$target,
      OptionalParameter<"::mlir::IntegerAttr">:$delayTicks,
      OptionalParameter<"::mlir::FloatAttr">:$delayFemtoseconds);
  let assemblyFormat = "`<` struct(params) `>`";
  let genVerifyDecl = 1;
}
def UPFSwitchAcknowledgmentArrayAttr : TypedArrayAttrBase<
    UPFSwitchAcknowledgmentAttr, "UPF switch acknowledgments">;
def UPFSupplyExpressionTokenAttr : UPFAttr<"SupplyExpressionToken", "supply_token"> {
  let summary = "typed supply predicate operand/operator (1801 6.5.4)";
  let description = [{
    origin_functions preserves resolved raw-reference roles before electrical
    canonicalization. An explicit empty list denotes an external value with no
    function role in this set. Absence retains legacy raw alias inference.
    These roles validate usage without changing the predicate's supply value.
  }];
  let parameters = (ins EnumParameter<UPFSupplyExpressionOpcode>:$opcode,
      OptionalParameter<"::mlir::FlatSymbolRefAttr">:$supply,
      OptionalParameter<"::mlir::StringAttr">:$function,
      OptionalParameter<"::mlir::IntegerAttr">:$value,
      OptionalParameter<"::mlir::FloatAttr">:$real,
      OptionalParameter<"::mlir::ArrayAttr">:$origin_functions);
  let assemblyFormat = "`<` struct(params) `>`";
  let genVerifyDecl = 1;
}
def UPFSupplyExpressionAttr : UPFAttr<"SupplyExpression", "supply_expression"> {
  let parameters = (ins "::mlir::ArrayAttr":$tokens);
  let assemblyFormat = "`<` $tokens `>`";
  let genVerifyDecl = 1;
}
def UPFCrossingSelectorAttr : UPFAttr<"CrossingSelector", "crossing_selector"> {
  let summary = "a selected HDL instance or whole port (IEEE 1801 6.45)";
  let parameters = (ins "::mlir::StringAttr":$path, "bool":$port);
  let assemblyFormat = "`<` struct(params) `>`";
  let genVerifyDecl = 1;
}
def UPFIsolationStrategyAttr : UPFAttr<"IsolationStrategy", "isolation_strategy"> {
  let summary = "a named isolation strategy with crossing selectors";
  let parameters = (ins "::mlir::StringAttr":$name,
      OptionalParameter<"::mlir::StringAttr">:$top,
      OptionalParameter<"::mlir::StringAttr">:$control,
      OptionalParameter<"::mlir::ArrayAttr">:$elements,
      "::mlir::ArrayAttr":$excluded,
      OptionalParameter<"::mlir::ArrayAttr">:$supplies,
      DefaultValuedParameter<"bool", "false">:$noIsolation,
      DefaultValuedParameter<"bool", "true">:$high,
      DefaultValuedParameter<"bool", "true">:$diffSupplyOnly,
      DefaultValuedParameter<"bool", "true">:$useFunctionalEquivalence,
      DefaultValuedParameter<"bool", "false">:$latchClamp,
      DefaultValuedParameter<"int64_t", "0">:$clamp);
  let assemblyFormat = "`<` struct(params) `>`";
  let genVerifyDecl = 1;
}
def UPFIsolationStrategyArrayAttr
    : TypedArrayAttrBase<UPFIsolationStrategyAttr, "UPF isolation strategies">;
def UPFRepeaterStrategyAttr : UPFAttr<"RepeaterStrategy", "repeater_strategy"> {
  let summary = "a named repeater strategy with crossing selectors (1801 6.49)";
  let parameters = (ins "::mlir::StringAttr":$name,
      OptionalParameter<"::mlir::ArrayAttr">:$elements,
      "::mlir::ArrayAttr":$excluded,
      "::mlir::FlatSymbolRefAttr":$supply);
  let assemblyFormat = "`<` struct(params) `>`";
  let genVerifyDecl = 1;
}
def UPFRepeaterStrategyArrayAttr
    : TypedArrayAttrBase<UPFRepeaterStrategyAttr, "UPF repeater strategies">;
def UPFPowerStateAttr : UPFAttr<"PowerState", "power_state"> {
  let summary = "deferred supply-set power state (1801 6.5/9.3.2)";
  let parameters = (ins "::mlir::StringAttr":$name,
      OptionalParameter<"::talos::upf::SupplyExpressionAttr">:$condition,
      EnumParameter<UPFSimstate>:$simstate,
      DefaultValuedParameter<"bool", "false">:$illegal,
      OptionalParameter<"::talos::upf::ExpressionAttr">:$logicCondition,
      OptionalParameter<"::mlir::StringAttr">:$abstractState);
  let assemblyFormat = "`<` struct(params) `>`";
  let genVerifyDecl = 1;
}
def UPFPowerStateArrayAttr : TypedArrayAttrBase<UPFPowerStateAttr, "UPF supply power-state array">;
def UPFStateTransitionAttr : UPFAttr<"StateTransition", "state_transition"> {
  let summary = "named transition between power states (IEEE 1801 6.7)";
  let parameters = (ins "::mlir::StringAttr":$name, "::mlir::ArrayAttr":$from,
      "::mlir::ArrayAttr":$to, "::mlir::ArrayAttr":$paired, "bool":$illegal);
  let assemblyFormat = "`<` struct(params) `>`";
  let genVerifyDecl = 1;
}
def UPFStateTransitionArrayAttr : TypedArrayAttrBase<UPFStateTransitionAttr,
    "UPF named power-state transitions">;
#endif
