//===- SDFAttrs.td - Exact normalized SDF attributes -------*- tablegen -*-===//

#ifndef TALOS_DIALECT_SDF_SDFATTRS_TD
#define TALOS_DIALECT_SDF_SDFATTRS_TD

include "talos/Dialect/SDF/SDFDialect.td"
include "talos/Dialect/SDF/SDFEnums.td"
include "mlir/IR/AttrTypeBase.td"
include "mlir/IR/BuiltinAttributes.td"

class SDFAttr<string name, string attrMnemonic, list<Trait> traits = []>
    : AttrDef<TalosSDFDialect, name, traits> {
  let mnemonic = attrMnemonic;
}

def SDFDecimalAttr : SDFAttr<"Decimal", "decimal"> {
  let summary = "one exact signed decimal spelling";
  let parameters = (ins "::mlir::StringAttr":$spelling);
  let assemblyFormat = "`<` $spelling `>`";
  let genVerifyDecl = 1;
}

def SDFTimeScaleAttr : SDFAttr<"TimeScale", "timescale"> {
  let summary = "exact SDF TIMESCALE amount and unit";
  let parameters = (ins SDFDecimalAttr:$amount,
      EnumParameter<SDFTimeUnit>:$unit);
  let assemblyFormat = "`<` struct(params) `>`";
  let genVerifyDecl = 1;
}

def SDFPortAttr : SDFAttr<"Port", "port"> {
  let summary = "one fixed SDF port specification";
  let parameters = (ins "::mlir::StringAttr":$name, "bool":$hasIndex,
      "int64_t":$index, EnumParameter<SDFEdge>:$edge);
  let assemblyFormat = "`<` struct(params) `>`";
  let genVerifyDecl = 1;
}

def SDFPortArrayAttr : TypedArrayAttrBase<SDFPortAttr, "SDF port array"> {
  let constBuilderCall = "$_builder.getArrayAttr($0)";
}

def SDFConditionAttr : SDFAttr<"Condition", "condition"> {
  let summary = "SDF conditional expression in postfix order";
  let description = [{
    Each token is a string: `id:` with a name, `value:` with an integer, X or Z,
    `unary:` or `binary:` with the operator as the file writes it, or the name
    of another operation. Parentheses are gone. talos::sdf::PathCondition
    makes and compares the tokens (IEEE 1800-2023 32.4.1).
  }];
  let parameters = (ins "::mlir::ArrayAttr":$tokens);
  let assemblyFormat = "`<` $tokens `>`";
  let genVerifyDecl = 1;
}

def SDFTimingEventAttr : SDFAttr<"TimingEvent", "timing_event"> {
  let summary = "one timing-check port event and optional condition";
  let parameters = (ins SDFPortAttr:$port,
      OptionalParameter<"::talos::sdf::ConditionAttr">:$condition);
  let assemblyFormat = "`<` struct(params) `>`";
  let genVerifyDecl = 1;
}

def SDFTimingEventArrayAttr
    : TypedArrayAttrBase<SDFTimingEventAttr, "SDF timing-event array"> {
  let constBuilderCall = "$_builder.getArrayAttr($0)";
}

def SDFDelayValueAttr : SDFAttr<"DelayValue", "delay_value"> {
  let summary = "empty, scalar, or min:typ:max exact decimal delay value";
  let parameters = (ins EnumParameter<SDFDelayValueForm>:$form,
      OptionalParameter<"::talos::sdf::DecimalAttr">:$min,
      OptionalParameter<"::talos::sdf::DecimalAttr">:$typ,
      OptionalParameter<"::talos::sdf::DecimalAttr">:$max);
  let assemblyFormat = "`<` struct(params) `>`";
  let genVerifyDecl = 1;
}

def SDFDelayValueArrayAttr
    : TypedArrayAttrBase<SDFDelayValueAttr, "SDF delay-value array"> {
  let constBuilderCall = "$_builder.getArrayAttr($0)";
}

#endif // TALOS_DIALECT_SDF_SDFATTRS_TD
