//===- SlangOpsBase.td - Semantic AST operation schemas -*- tablegen -*-===//

#ifndef TALOS_DIALECT_SLANG_SLANGOPSBASE_TD
#define TALOS_DIALECT_SLANG_SLANGOPSBASE_TD

include "talos/Dialect/Slang/SlangDialect.td"
include "talos/Dialect/Slang/SlangEnums.td"
include "talos/Dialect/Slang/SlangTypes.td"
include "mlir/IR/OpBase.td"
include "mlir/IR/SymbolInterfaces.td"

def SlangSemanticASTNode : NativeOpTrait<"SemanticASTNode">;
def SlangSemanticDeclarativeNode
    : NativeOpTrait<"SemanticDeclarativeNode">;
def SlangSemanticExpressionNode
    : NativeOpTrait<"SemanticExpressionNode">;
def SlangSemanticTimingNode : NativeOpTrait<"SemanticTimingNode">;
def SlangSemanticReferenceRootNode
    : NativeOpTrait<"SemanticReferenceRootNode">;
def SlangPatternVariableNode : NativeOpTrait<"PatternVariableNode">;
def SlangTaggedPatternNode : NativeOpTrait<"TaggedPatternNode">;
def SlangPatternBindingNode : NativeOpTrait<"PatternBindingNode">;
def SlangAggregateFieldNode : NativeOpTrait<"AggregateFieldNode">;
def SlangFormalArgumentNode : NativeOpTrait<"FormalArgumentNode">;
def SlangCoverageGroupNode : NativeOpTrait<"CoverageGroupNode">;
def SlangCoveragePointNode : NativeOpTrait<"CoveragePointNode">;
def SlangCoverageCrossNode : NativeOpTrait<"CoverageCrossNode">;
def SlangCoverageBinNode : NativeOpTrait<"CoverageBinNode">;
def SlangCoverageBlockEventNode
    : NativeOpTrait<"CoverageBlockEventNode">;
def SlangCoverageClockingEventNode
    : NativeOpTrait<"CoverageClockingEventNode">;
def SlangCoverageOptionNode : NativeOpTrait<"CoverageOptionNode">;
def SlangCoverageSelectorNode : NativeOpTrait<"CoverageSelectorNode">;
def RejectInvalidSemanticNode : NativeOpTrait<"RejectInvalidSemanticNode">;
def SlangVerifySemanticReferenceGraph
    : NativeOpTrait<"VerifySemanticReferenceGraph">;
def SlangVerifyRepetitionMetadata
    : NativeOpTrait<"VerifyRepetitionMetadata">;
def SlangVerifySequenceRangeMetadata
    : NativeOpTrait<"VerifySequenceRangeMetadata">;
def SlangLexicalAssertionBody : NativeOpTrait<"LexicalAssertionBody">;
def SlangVerifyLexicalSequenceDelays
    : NativeOpTrait<"VerifyLexicalSequenceDelays">;
def SlangVerifyAssertionDeclarationMetadata
    : NativeOpTrait<"VerifyAssertionDeclarationMetadata">;
def SlangVerifyAssertionInvocationMetadata
    : NativeOpTrait<"VerifyAssertionInvocationMetadata">;
def SlangVerifyCheckerInstanceMetadata
    : NativeOpTrait<"VerifyCheckerInstanceMetadata">;
def SlangVerifyProceduralCheckerMetadata
    : NativeOpTrait<"VerifyProceduralCheckerMetadata">;
def SlangVerifyCovergroupTypeMetadata
    : NativeOpTrait<"VerifyCovergroupTypeMetadata">;
def SlangVerifyCoverageOptionContainerMetadata
    : NativeOpTrait<"VerifyCoverageOptionContainerMetadata">;
def SlangVerifyCoverpointMetadata
    : NativeOpTrait<"VerifyCoverpointMetadata">;
def SlangVerifyCoverCrossMetadata
    : NativeOpTrait<"VerifyCoverCrossMetadata">;
def SlangVerifyCoverageOptionMetadata
    : NativeOpTrait<"VerifyCoverageOptionMetadata">;
def SlangVerifyCoverageBinMetadata
    : NativeOpTrait<"VerifyCoverageBinMetadata">;
def SlangVerifyCoverageBlockEventMetadata
    : NativeOpTrait<"VerifyCoverageBlockEventMetadata">;
def SlangVerifyCoverageConditionSelectorMetadata
    : NativeOpTrait<"VerifyCoverageConditionSelectorMetadata">;
def SlangVerifyCoverageUnarySelectorMetadata
    : NativeOpTrait<"VerifyCoverageUnarySelectorMetadata">;
def SlangVerifyCoverageBinarySelectorMetadata
    : NativeOpTrait<"VerifyCoverageBinarySelectorMetadata">;
def SlangVerifyCoverageSetSelectorMetadata
    : NativeOpTrait<"VerifyCoverageSetSelectorMetadata">;
def SlangVerifyCoverageWithSelectorMetadata
    : NativeOpTrait<"VerifyCoverageWithSelectorMetadata">;
def SlangVerifyCoverageCrossIdSelectorMetadata
    : NativeOpTrait<"VerifyCoverageCrossIdSelectorMetadata">;

// Only provenance is common to every semantic node. Category and kind data is
// declared by the narrower schemas below so malformed operations are rejected
// by generated ODS verification instead of being accepted as sparse payloads.
class SlangASTNodeOp<string mnemonic, list<Trait> traits = [],
                     dag semanticArgs = (ins)>
    : Op<SlangDialect, mnemonic,
         !listconcat([NoTerminator, SingleBlock, SlangSemanticASTNode],
                     traits)> {
  let summary = "Concrete elaborated slang semantic AST node";
  let description = [{
    Represents one elaborated slang AST node. Attributes carry its semantic
    fields and source provenance; the single-block body contains its child
    nodes. Expressions and references remain in the AST rather than producing
    SSA values. `node_id` identifies the source node, while symbol attributes
    and symbol tables preserve resolved references and scope ownership.
  }];
  let arguments = !con((ins
    I64Attr:$node_id,
    OptionalAttr<TypeAttr>:$source_range,
    OptionalAttr<TypeAttr>:$original_source_range,
    OptionalAttr<DictArrayAttr>:$macro_expansion_stack,
    OptionalAttr<StrAttr>:$source_file,
    OptionalAttr<I64Attr>:$source_end_line,
    OptionalAttr<I64Attr>:$source_end_column,
    OptionalAttr<StrAttr>:$macro_name
  ), semanticArgs);
  let regions = (region AnyRegion:$body);
  let assemblyFormat = "prop-dict attr-dict-with-keyword $body";
}

class SlangInvalidASTNodeOp<string mnemonic>
    : SlangASTNodeOp<mnemonic, [RejectInvalidSemanticNode]>;

class SlangSymbolASTNodeOp<string mnemonic, list<Trait> traits = [],
                           dag symbolArgs = (ins)>
    : SlangASTNodeOp<mnemonic, !listconcat([Symbol], traits),
        !con((ins
          SymbolNameAttr:$sym_name,
          OptionalAttr<StrAttr>:$name,
          OptionalAttr<StrAttr>:$hierarchical_name,
          // The authored spelling of hierarchical_name, present only where
          // private compiler path components make the two differ
          // (ClassPath.h). User-visible output prints this spelling.
          OptionalAttr<StrAttr>:$display_hierarchical_name,
          OptionalAttr<TypeAttr>:$semantic_type,
          OptionalAttr<TypeArrayAttr>:$declared_selection_types,
          OptionalAttr<DenseBoolArrayAttr>:$declared_selection_signedness
        ), symbolArgs)> {
  let assemblyFormat = "$sym_name prop-dict attr-dict-with-keyword $body";
}

// Every semantic scope is a symbol table and is isolated from above. The AST is
// a pure attribute-and-region tree with no SSA values, so isolation is always
// satisfied; declaring it lets MLIR verify and schedule analysis and
// optimization passes over each scope in parallel. Cross-scope references are
// symbolic (SymbolRefAttr), so they legitimately cross the isolation boundary
// through the symbol mechanism rather than through captured SSA values.
class SlangSymbolTableASTNodeOp<string mnemonic, dag symbolArgs = (ins),
                                 list<Trait> traits = []>
    : SlangSymbolASTNodeOp<mnemonic,
        !listconcat([SymbolTable, IsolatedFromAbove], traits),
        symbolArgs>;

class SlangInstanceArrayASTNodeOp<string mnemonic>
    : SlangSymbolTableASTNodeOp<mnemonic,
        (ins OptionalAttr<DenseI64ArrayAttr>:$array_range)> {
  let description = [{
    The body contains one element per source index in ascending numeric index
    order, independent of the declared direction in `array_range`. Nested
    instance-array nodes repeat this contract for the next dimension.
  }];
}

class SlangGenerateBlockArrayASTNodeOp<string mnemonic>
    : SlangSymbolTableASTNodeOp<mnemonic,
        (ins OptionalAttr<DenseI64ArrayAttr>:$array_indices)>;

class SlangRootASTNodeOp<string mnemonic>
    : SlangSymbolASTNodeOp<mnemonic,
        [SymbolTable, IsolatedFromAbove, SlangSemanticReferenceRootNode,
         SlangVerifySemanticReferenceGraph]>;

class SlangConstantSymbolASTNodeOp<string mnemonic>
    : SlangSymbolASTNodeOp<mnemonic, [], (ins StrAttr:$constant_value)>;

class SlangParameterSymbolASTNodeOp<string mnemonic>
    : SlangSymbolASTNodeOp<mnemonic, [], (ins
        StrAttr:$constant_value,
        OptionalAttr<UnitAttr>:$is_local_param,
        OptionalAttr<UnitAttr>:$has_explicit_range)>;

class SlangDefParamSymbolASTNodeOp<string mnemonic>
    : SlangSymbolASTNodeOp<mnemonic, [],
        (ins OptionalAttr<SymbolRefAttr>:$target)>;

class SlangTypeParameterSymbolASTNodeOp<string mnemonic>
    : SlangSymbolASTNodeOp<mnemonic, [],
        (ins OptionalAttr<UnitAttr>:$is_local_param)>;

class SlangDirectedSymbolASTNodeOp<string mnemonic>
    : SlangSymbolASTNodeOp<mnemonic, [], (ins SlangArgumentDirection:$direction)>;

class SlangDefinitionASTNodeOp<string mnemonic>
    : SlangSymbolTableASTNodeOp<mnemonic,
        (ins SlangDefinitionKind:$definition_kind)>;

class SlangProceduralBlockASTNodeOp<string mnemonic>
    : SlangSymbolASTNodeOp<mnemonic, [],
        (ins SlangProceduralBlockKind:$procedure_kind)>;

class SlangStatementBlockASTNodeOp<string mnemonic>
    : SlangSymbolTableASTNodeOp<mnemonic,
        (ins SlangStatementBlockKind:$block_kind)>;

class SlangSubroutineASTNodeOp<string mnemonic>
    : SlangSymbolTableASTNodeOp<mnemonic, (ins
        SlangSubroutineKind:$subroutine_kind,
        DefaultValuedAttr<SlangVariableLifetime,
          "::talos::slangir::VariableLifetime::Automatic">:$default_lifetime,
        DefaultValuedAttr<SlangVisibility,
          "::talos::slangir::Visibility::Public">:$member_visibility,
        OptionalAttr<UnitAttr>:$is_virtual,
        OptionalAttr<UnitAttr>:$is_declared_virtual,
        OptionalAttr<UnitAttr>:$is_pure,
        OptionalAttr<UnitAttr>:$is_static,
        OptionalAttr<UnitAttr>:$is_constructor,
        OptionalAttr<UnitAttr>:$is_interface_extern,
        OptionalAttr<UnitAttr>:$is_modport_import,
        OptionalAttr<UnitAttr>:$is_modport_export,
        OptionalAttr<UnitAttr>:$is_dpi_import,
        OptionalAttr<UnitAttr>:$is_dpi_context,
        OptionalAttr<UnitAttr>:$dpi_legacy,
        OptionalAttr<StrAttr>:$dpi_c_identifier,
        OptionalAttr<StrAttr>:$dpi_export_c_identifier,
        OptionalAttr<UnitAttr>:$is_builtin,
        OptionalAttr<UnitAttr>:$is_randomize,
        OptionalAttr<UnitAttr>:$is_fork_join,
        OptionalAttr<UnitAttr>:$has_defaulted_super_arg,
        OptionalAttr<UnitAttr>:$is_initial,
        OptionalAttr<UnitAttr>:$is_extends,
        OptionalAttr<UnitAttr>:$is_final,
        OptionalAttr<UnitAttr>:$is_pre_post_randomize,
        DefaultValuedAttr<I64Attr, "0">:$out_of_block_index,
        OptionalAttr<SymbolRefAttr>:$override_symbol,
        OptionalAttr<StrAttr>:$override_path,
        OptionalAttr<SymbolRefAttr>:$prototype_symbol,
        OptionalAttr<StrAttr>:$prototype_path,
        OptionalAttr<SymbolRefAttr>:$return_variable_symbol,
        OptionalAttr<StrAttr>:$return_variable_path,
        OptionalAttr<SymbolRefAttr>:$this_variable_symbol,
        OptionalAttr<StrAttr>:$this_variable_path
      )>;

class SlangMethodPrototypeASTNodeOp<string mnemonic>
    : SlangSymbolTableASTNodeOp<mnemonic, (ins
        SlangSubroutineKind:$subroutine_kind,
        DefaultValuedAttr<SlangVisibility,
          "::talos::slangir::Visibility::Public">:$member_visibility,
        OptionalAttr<UnitAttr>:$is_virtual,
        OptionalAttr<UnitAttr>:$is_declared_virtual,
        OptionalAttr<UnitAttr>:$is_pure,
        OptionalAttr<UnitAttr>:$is_static,
        OptionalAttr<UnitAttr>:$is_constructor,
        OptionalAttr<UnitAttr>:$is_interface_extern,
        OptionalAttr<UnitAttr>:$is_modport_import,
        OptionalAttr<UnitAttr>:$is_modport_export,
        OptionalAttr<UnitAttr>:$is_dpi_import,
        OptionalAttr<UnitAttr>:$is_dpi_context,
        OptionalAttr<UnitAttr>:$dpi_legacy,
        OptionalAttr<StrAttr>:$dpi_c_identifier,
        OptionalAttr<StrAttr>:$dpi_export_c_identifier,
        OptionalAttr<UnitAttr>:$is_builtin,
        OptionalAttr<UnitAttr>:$is_fork_join,
        OptionalAttr<UnitAttr>:$has_defaulted_super_arg,
        OptionalAttr<UnitAttr>:$is_initial,
        OptionalAttr<UnitAttr>:$is_extends,
        OptionalAttr<UnitAttr>:$is_final,
        OptionalAttr<SymbolRefAttr>:$subroutine_symbol,
        OptionalAttr<StrAttr>:$subroutine_path,
        OptionalAttr<SymbolRefAttr>:$override_symbol,
        OptionalAttr<StrAttr>:$override_path,
        I64Attr:$extern_implementation_count,
        SymbolRefArrayAttr:$extern_implementation_symbols,
        StrArrayAttr:$extern_implementation_paths
      ), [SlangSemanticDeclarativeNode]>;

class SlangVariableSymbolASTNodeOp<string mnemonic,
                                   dag variableArgs = (ins),
                                   list<Trait> traits = []>
    : SlangSymbolASTNodeOp<mnemonic, traits, !con((ins
        DefaultValuedAttr<SlangVariableLifetime,
          "::talos::slangir::VariableLifetime::Automatic">:$lifetime,
        DefaultValuedAttr<SlangRandMode,
          "::talos::slangir::RandMode::None">:$rand_mode,
        OptionalAttr<UnitAttr>:$is_const,
        OptionalAttr<UnitAttr>:$is_compiler_generated,
        OptionalAttr<UnitAttr>:$is_immutable_coverage_option,
        OptionalAttr<UnitAttr>:$is_coverage_sample_formal,
        OptionalAttr<UnitAttr>:$is_checker_free_variable,
        OptionalAttr<UnitAttr>:$is_ref_static
      ), variableArgs)>;

class SlangClassPropertyASTNodeOp<string mnemonic>
    : SlangVariableSymbolASTNodeOp<mnemonic,
        (ins DefaultValuedAttr<SlangVisibility,
          "::talos::slangir::Visibility::Public">:$member_visibility)>;

class SlangFormalArgumentASTNodeOp<string mnemonic>
    : SlangVariableSymbolASTNodeOp<mnemonic, (ins
        SlangArgumentDirection:$direction,
        OptionalAttr<SymbolRefAttr>:$merged_variable_symbol,
        OptionalAttr<StrAttr>:$merged_variable_path
      ), [SlangFormalArgumentNode]>;

class SlangIteratorASTNodeOp<string mnemonic>
    : SlangVariableSymbolASTNodeOp<mnemonic, (ins
        TypeAttr:$array_type,
        StrAttr:$index_method_name
      )>;

class SlangClockVarASTNodeOp<string mnemonic>
    : SlangVariableSymbolASTNodeOp<mnemonic, (ins
        SlangArgumentDirection:$direction,
        SlangEdgeKind:$input_edge,
        SlangEdgeKind:$output_edge,
        BoolAttr:$has_input_delay,
        BoolAttr:$has_output_delay
      )>;

class SlangClockingBlockASTNodeOp<string mnemonic>
    : SlangSymbolTableASTNodeOp<mnemonic, (ins
        BoolAttr:$is_default,
        BoolAttr:$is_global
      )>;

class SlangAssertionPortASTNodeOp<string mnemonic>
    : SlangSymbolASTNodeOp<mnemonic, [SlangSemanticDeclarativeNode], (ins
        OptionalAttr<SlangArgumentDirection>:$direction,
        BoolAttr:$has_default_value,
        BoolAttr:$is_local_variable
      )>;

class SlangAssertionDeclarationASTNodeOp<string mnemonic>
    : SlangSymbolTableASTNodeOp<mnemonic, (ins
        I64Attr:$port_count,
        SymbolRefArrayAttr:$port_symbols,
        StrArrayAttr:$port_paths,
        BoolAttr:$has_default_instance,
        OptionalAttr<SymbolRefAttr>:$default_clocking_symbol,
        OptionalAttr<StrAttr>:$default_clocking_path
      ), [SlangVerifyAssertionDeclarationMetadata]>;

class SlangLocalAssertionVarASTNodeOp<string mnemonic>
    : SlangVariableSymbolASTNodeOp<mnemonic, (ins
        OptionalAttr<SymbolRefAttr>:$formal_port_symbol,
        OptionalAttr<StrAttr>:$formal_port_path
      )>;

class SlangCheckerDeclarationASTNodeOp<string mnemonic>
    : SlangSymbolTableASTNodeOp<mnemonic, (ins
        I64Attr:$port_count,
        SymbolRefArrayAttr:$port_symbols,
        StrArrayAttr:$port_paths
      ), [SlangVerifyAssertionDeclarationMetadata]>;

class SlangCheckerInstanceASTNodeOp<string mnemonic>
    : SlangSymbolTableASTNodeOp<mnemonic, (ins
        SymbolRefAttr:$referenced_checker_symbol,
        StrAttr:$referenced_checker_path,
        I64Attr:$connection_count,
        SymbolRefArrayAttr:$connection_formal_symbols,
        StrArrayAttr:$connection_formal_paths,
        DenseI64ArrayAttr:$connection_actual_kinds,
        DenseI64ArrayAttr:$connection_has_actual,
        DenseI64ArrayAttr:$connection_has_output_initial,
        DenseI64ArrayAttr:$connection_attribute_counts,
        BoolAttr:$is_procedural,
        OptionalAttr<BoolAttr>:$is_from_bind,
        OptionalAttr<BoolAttr>:$is_below_bind,
        OptionalAttr<BoolAttr>:$is_bind_target,
        OptionalAttr<StrAttr>:$selected_cell
      ), [SlangVerifyCheckerInstanceMetadata]> {
  let hasVerifier = 1;
}

class SlangCheckerInstanceBodyASTNodeOp<string mnemonic>
    : SlangSymbolTableASTNodeOp<mnemonic, (ins
        SymbolRefAttr:$referenced_checker_symbol,
        StrAttr:$referenced_checker_path,
        SymbolRefAttr:$parent_instance_symbol,
        StrAttr:$parent_instance_path,
        I64Attr:$instance_depth,
        I64Attr:$instance_flags,
        BoolAttr:$is_procedural
      )>;

class SlangFieldASTNodeOp<string mnemonic>
    : SlangVariableSymbolASTNodeOp<mnemonic, (ins
        I64Attr:$bit_offset,
        I64Attr:$field_index
      ), [SlangAggregateFieldNode]>;

class SlangPatternVarASTNodeOp<string mnemonic>
    : SlangVariableSymbolASTNodeOp<mnemonic, (ins),
        [SlangPatternBindingNode]>;

class SlangConstraintBlockASTNodeOp<string mnemonic>
    : SlangSymbolTableASTNodeOp<mnemonic, (ins
        OptionalAttr<UnitAttr>:$is_pure,
        OptionalAttr<UnitAttr>:$is_static,
        OptionalAttr<UnitAttr>:$is_extern,
        OptionalAttr<UnitAttr>:$is_explicit_extern,
        OptionalAttr<UnitAttr>:$is_initial,
        OptionalAttr<UnitAttr>:$is_extends,
        OptionalAttr<UnitAttr>:$is_final,
        DefaultValuedAttr<I64Attr, "0">:$out_of_block_index,
        OptionalAttr<SymbolRefAttr>:$this_variable_symbol,
        OptionalAttr<StrAttr>:$this_variable_path
      ), [SlangSemanticDeclarativeNode]>;

class SlangGenericClassDefASTNodeOp<string mnemonic>
    : SlangSymbolTableASTNodeOp<
          mnemonic,
          (ins BoolAttr:$is_interface,
              OptionalAttr<BoolAttr>:$is_abstract,
              OptionalAttr<SymbolRefAttr>:$lexical_definition,
              I64Attr:$specialization_count,
              OptionalAttr<SymbolRefAttr>:$first_forward_declaration_symbol,
              OptionalAttr<StrAttr>:$first_forward_declaration_path),
          [SlangSemanticDeclarativeNode,
           DeclareOpInterfaceMethods<SymbolUserOpInterface>]>;

class SlangInstanceASTNodeOp<string mnemonic>
    : SlangSymbolTableASTNodeOp<mnemonic, (ins
        OptionalAttr<SymbolRefAttr>:$referenced_symbol,
        OptionalAttr<StrAttr>:$referenced_path,
        OptionalAttr<BoolAttr>:$is_uninstantiated,
        OptionalAttr<BoolAttr>:$is_virtual_interface_type_instance,
        OptionalAttr<BoolAttr>:$is_from_bind,
        OptionalAttr<BoolAttr>:$is_below_bind,
        OptionalAttr<BoolAttr>:$is_bind_target,
        OptionalAttr<StrAttr>:$selected_cell,
        OptionalAttr<StrAttr>:$configuration,
        OptionalAttr<StrAttr>:$configuration_root,
        OptionalAttr<StrArrayAttr>:$configuration_liblist,
        OptionalAttr<StrAttr>:$configuration_rule_kind,
        OptionalAttr<TypeAttr>:$configuration_rule_source_range
      )> {
  let hasVerifier = 1;
}

def PortConnectionOp : Op<SlangDialect, "port.connection", [
    NoTerminator, SlangSemanticASTNode
  ]> {
  let summary = "one resolved scalar elaborated port connection";
  let description = [{
    Records Slang's resolved formal association independently of source child
    order. `internal` contains the instance-side endpoint expression and
    `actual` contains the fully converted parent-side expression. Either
    region can be empty for interface and open associations.
  }];
  let arguments = (ins
    I64Attr:$node_id,
    SymbolRefAttr:$formal_symbol,
    StrAttr:$formal_path,
    I64Attr:$formal_ordinal,
    OptionalAttr<StrAttr>:$formal_name,
    UnitAttr:$formal_explicit_name,
    SlangArgumentDirection:$direction,
    TypeAttr:$formal_type,
    BoolAttr:$is_net,
    BoolAttr:$is_ansi,
    BoolAttr:$actual_is_constant,
    OptionalAttr<BoolAttr>:$unconnected_drive_value,
    SlangPortConnectionKind:$provenance,
    OptionalAttr<SymbolRefAttr>:$internal_symbol,
    OptionalAttr<StrAttr>:$internal_path,
    OptionalAttr<SymbolRefAttr>:$interface_instance_symbol,
    OptionalAttr<StrAttr>:$interface_instance_path,
    OptionalAttr<DenseI64ArrayAttr>:$interface_shape,
    OptionalAttr<StrAttr>:$selected_modport,
    OptionalAttr<SlangDriveStrength>:$drive_strength0,
    OptionalAttr<SlangDriveStrength>:$drive_strength1,
    OptionalAttr<StrAttr>:$unsupported_delay
  );
  let regions = (region AnyRegion:$internal, AnyRegion:$actual);
  let assemblyFormat = "prop-dict attr-dict-with-keyword $internal $actual";
}

class SlangContinuousAssignASTNodeOp<string mnemonic>
    : SlangSymbolASTNodeOp<mnemonic, [], (ins
        OptionalAttr<SlangDriveStrength>:$drive_strength0,
        OptionalAttr<SlangDriveStrength>:$drive_strength1,
        OptionalAttr<DenseI64ArrayAttr>:$delay_fs,
        OptionalAttr<StrAttr>:$unsupported_delay
      )>;

class SlangPrimitiveInstanceASTNodeOp<string mnemonic>
    : SlangSymbolASTNodeOp<mnemonic, [], (ins
        OptionalAttr<SlangDriveStrength>:$drive_strength0,
        OptionalAttr<SlangDriveStrength>:$drive_strength1,
        OptionalAttr<DenseI64ArrayAttr>:$delay_fs,
        OptionalAttr<StrAttr>:$unsupported_delay
      )>;

class SlangNetSymbolASTNodeOp<string mnemonic>
    : SlangSymbolASTNodeOp<mnemonic, [], (ins
        SlangNetKind:$net_kind,
        BoolAttr:$is_implicit,
        DefaultValuedAttr<SlangNetExpansionHint,
          "::talos::slangir::NetExpansionHint::None">:$expansion_hint,
        OptionalAttr<SymbolRefAttr>:$nettype_symbol,
        OptionalAttr<StrAttr>:$nettype_path,
        OptionalAttr<SymbolRefAttr>:$resolution_function_symbol,
        OptionalAttr<StrAttr>:$resolution_function_path,
        OptionalAttr<SlangDriveStrength>:$drive_strength0,
        OptionalAttr<SlangDriveStrength>:$drive_strength1,
        OptionalAttr<SlangChargeStrength>:$charge_strength,
        OptionalAttr<DenseI64ArrayAttr>:$delay_fs,
        OptionalAttr<StrAttr>:$unsupported_delay
      )>;

// slang data types are Symbols. Aggregate, class, and covergroup types are
// additionally Scopes and therefore use the scope form.
class SlangTypeASTNodeOp<string mnemonic, list<Trait> traits = [],
                         dag typeArgs = (ins)>
    : SlangASTNodeOp<mnemonic, !listconcat([Symbol], traits),
        !con((ins
          SymbolNameAttr:$sym_name,
          OptionalAttr<StrAttr>:$name,
          OptionalAttr<StrAttr>:$hierarchical_name,
          // The authored spelling of hierarchical_name, present only where
          // private compiler path components make the two differ
          // (ClassPath.h). User-visible output prints this spelling.
          OptionalAttr<StrAttr>:$display_hierarchical_name,
          TypeAttr:$semantic_type
        ), typeArgs)> {
  let assemblyFormat = "$sym_name prop-dict attr-dict-with-keyword $body";
}

class SlangScopeTypeASTNodeOp<string mnemonic, dag typeArgs = (ins),
                               list<Trait> traits = []>
    : SlangTypeASTNodeOp<mnemonic,
        !listconcat([SymbolTable, IsolatedFromAbove], traits), typeArgs>;

class SlangNetTypeASTNodeOp<string mnemonic>
    : SlangTypeASTNodeOp<mnemonic, [], (ins
        SlangNetKind:$net_kind,
        TypeAttr:$data_type,
        BoolAttr:$is_builtin,
        OptionalAttr<SymbolRefAttr>:$aliased_nettype_symbol,
        OptionalAttr<StrAttr>:$aliased_nettype_path,
        OptionalAttr<SymbolRefAttr>:$resolution_function_symbol,
        OptionalAttr<StrAttr>:$resolution_function_path
      )>;

class SlangClassTypeASTNodeOp<string mnemonic>
    : SlangScopeTypeASTNodeOp<
          mnemonic,
          (ins BoolAttr:$is_abstract,
              OptionalAttr<SymbolRefAttr>:$lexical_definition,
              BoolAttr:$is_interface, BoolAttr:$is_final,
              BoolAttr:$is_uninstantiated, OptionalAttr<TypeAttr>:$base_class,
              TypeArrayAttr:$implemented_interfaces,
              TypeArrayAttr:$declared_interfaces,
              OptionalAttr<SymbolRefAttr>:$generic_class_symbol,
              OptionalAttr<StrAttr>:$generic_class_path,
              SymbolRefArrayAttr:$generic_parameter_symbols,
              StrArrayAttr:$generic_parameter_paths,
              OptionalAttr<SymbolRefAttr>:$this_variable_symbol,
              OptionalAttr<StrAttr>:$this_variable_path,
              OptionalAttr<SymbolRefAttr>:$constructor_symbol,
              OptionalAttr<StrAttr>:$constructor_path,
              BoolAttr:$has_base_constructor_call, I64Attr:$bitstream_width,
              BoolAttr:$has_cycles),
          [SlangSemanticDeclarativeNode,
           DeclareOpInterfaceMethods<SymbolUserOpInterface>]>;

class SlangCovergroupTypeASTNodeOp<string mnemonic>
    : SlangScopeTypeASTNodeOp<mnemonic,
        (ins OptionalAttr<TypeAttr>:$base_group,
             I64Attr:$constructor_argument_count,
             SymbolRefArrayAttr:$constructor_formals,
             I64Attr:$sample_formal_count,
             SymbolRefArrayAttr:$sample_formals,
             SlangCoverageEventKind:$coverage_event_kind,
             BoolAttr:$has_coverage_event),
        [SlangSemanticDeclarativeNode, SlangCoverageGroupNode,
         SlangVerifyCovergroupTypeMetadata]>;

class SlangCovergroupBodyASTNodeOp<string mnemonic>
    : SlangSymbolTableASTNodeOp<mnemonic, (ins I64Attr:$option_count),
        [SlangVerifyCoverageOptionContainerMetadata]>;

class SlangCoverpointASTNodeOp<string mnemonic>
    : SlangSymbolTableASTNodeOp<mnemonic, (ins
        BoolAttr:$has_iff,
        DefaultValuedAttr<BoolAttr, "false">:$has_explicit_type,
        I64Attr:$option_count,
        SlangCoverageExpressionRoleArrayAttr:$expression_roles
      ), [SlangCoveragePointNode, SlangVerifyCoverpointMetadata]>;

class SlangCoverCrossASTNodeOp<string mnemonic>
    : SlangSymbolTableASTNodeOp<mnemonic, (ins
        I64Attr:$target_count,
        SymbolRefArrayAttr:$target_symbols,
        BoolAttr:$has_iff,
        I64Attr:$option_count,
        SlangCoverageExpressionRoleArrayAttr:$expression_roles
      ), [SlangCoverageCrossNode, SlangVerifyCoverCrossMetadata]>;

def CoverageOptionOp : SlangASTNodeOp<"coverage.option",
    [SlangSemanticDeclarativeNode, SlangCoverageOptionNode,
     SlangVerifyCoverageOptionMetadata], (ins
      SlangCoverageOptionOwnerKind:$owner_kind,
      SlangCoverageOptionScopeKind:$scope_kind,
      SlangCoverageOptionKind:$option_kind,
      SymbolRefAttr:$owner_symbol
    )>;

class SlangCoverageBinASTNodeOp<string mnemonic>
    : SlangSymbolASTNodeOp<mnemonic,
        [SlangSemanticDeclarativeNode, SlangCoverageBinNode,
         SlangVerifyCoverageBinMetadata], (ins
        SlangCoverageBinKind:$bins_kind,
        BoolAttr:$is_array,
        BoolAttr:$is_wildcard,
        BoolAttr:$is_default,
        BoolAttr:$is_default_sequence,
        BoolAttr:$has_iff,
        BoolAttr:$has_number_of_bins,
        BoolAttr:$has_set_coverage,
        BoolAttr:$has_with,
        I64Attr:$value_count,
        I64Attr:$transition_set_count,
        DenseI64ArrayAttr:$child_roles,
        DenseI64ArrayAttr:$transition_set_range_counts,
        DenseI64ArrayAttr:$transition_range_item_counts,
        DenseI64ArrayAttr:$transition_range_repeat_kinds,
        DenseI64ArrayAttr:$transition_range_has_repeat_from,
        DenseI64ArrayAttr:$transition_range_has_repeat_to
      )>;

class SlangExpressionASTNodeOp<string mnemonic, dag expressionArgs = (ins),
                               list<Trait> traits = []>
    : SlangASTNodeOp<mnemonic,
        !listconcat([SlangSemanticExpressionNode], traits),
        !con((ins TypeAttr:$semantic_type), expressionArgs)>;

class SlangAssertionInstanceExpressionASTNodeOp<string mnemonic>
    : SlangExpressionASTNodeOp<mnemonic, (ins
        SymbolRefAttr:$referenced_symbol,
        StrAttr:$referenced_path,
        I64Attr:$argument_count,
        SymbolRefArrayAttr:$argument_formal_symbols,
        StrArrayAttr:$argument_formal_paths,
        DenseI64ArrayAttr:$argument_kinds,
        I64Attr:$local_variable_count,
        SymbolRefArrayAttr:$local_variable_symbols,
        StrArrayAttr:$local_variable_paths,
        DenseI64ArrayAttr:$local_variable_has_initializer,
        BoolAttr:$is_recursive_property,
        BoolAttr:$has_expanded_body
      ), [SlangVerifyAssertionInvocationMetadata]>;

class SlangStructuredAssignmentPatternASTNodeOp<string mnemonic>
    : SlangExpressionASTNodeOp<mnemonic, (ins
        I64Attr:$member_setter_count,
        OptionalAttr<DenseI64ArrayAttr>:$member_setter_ordinals,
        I64Attr:$type_setter_count,
        OptionalAttr<TypeArrayAttr>:$type_setter_types,
        I64Attr:$index_setter_count,
        BoolAttr:$has_default_setter
      )> {
  let hasVerifier = 1;
}

class SlangStreamingConcatenationASTNodeOp<string mnemonic>
    : SlangExpressionASTNodeOp<mnemonic, (ins
        I64Attr:$slice_size,
        I64Attr:$bitstream_width,
        I64Attr:$stream_count,
        DenseI64ArrayAttr:$stream_with_flags,
        BoolAttr:$is_fixed_size
      )> {
  let hasVerifier = 1;
}

class SlangConstantExpressionASTNodeOp<string mnemonic>
    : SlangExpressionASTNodeOp<mnemonic, (ins
        StrAttr:$constant_value,
        OptionalAttr<BoolAttr>:$is_declared_unsized
      )>;

class SlangTimeLiteralASTNodeOp<string mnemonic>
    : SlangExpressionASTNodeOp<mnemonic,
        (ins StrAttr:$constant_value, StrAttr:$time_scale)>;

class SlangReferenceExpressionASTNodeOp<string mnemonic>
    : SlangExpressionASTNodeOp<mnemonic, (ins
        SymbolRefAttr:$referenced_symbol,
        StrAttr:$referenced_path
      )>;

class SlangCallExpressionASTNodeOp<string mnemonic>
    : SlangExpressionASTNodeOp<mnemonic, (ins
        StrAttr:$callee_name,
        BoolAttr:$is_system_call,
        // Exact bound builtin-method identity, independent of receiver layout.
        UnitAttr:$is_builtin_method,
        SlangSubroutineKind:$subroutine_kind,
        I64Attr:$argument_count,
        BoolAttr:$has_this_class,
        BoolAttr:$is_super_class,
        BoolAttr:$has_output_arguments,
        OptionalAttr<SymbolRefAttr>:$referenced_symbol,
        OptionalAttr<StrAttr>:$referenced_path,
        OptionalAttr<SymbolRefAttr>:$system_scope_symbol,
        OptionalAttr<StrAttr>:$system_scope_path,
        // The authored spelling of system_scope_path where it differs.
        OptionalAttr<StrAttr>:$system_scope_display_path,
        OptionalAttr<StrAttr>:$system_library_cell,
        OptionalAttr<SymbolRefAttr>:$iterator_variable_symbol,
        OptionalAttr<StrAttr>:$iterator_variable_path,
        BoolAttr:$has_iterator_expression,
        BoolAttr:$has_inline_constraints,
        ArrayAttr:$constraint_restrictions,
        OptionalAttr<DenseI64ArrayAttr>:$defaulted_arguments,
        OptionalAttr<SlangDynamicCastKind>:$dynamic_cast_kind,
        OptionalAttr<StrArrayAttr>:$dynamic_cast_enum_values,
        OptionalAttr<StrArrayAttr>:$enum_method_values,
        OptionalAttr<StrArrayAttr>:$enum_method_names,
        OptionalAttr<StrAttr>:$typename_spelling,
        OptionalAttr<StrArrayAttr>:$readmem_enum_key_values,
        OptionalAttr<StrArrayAttr>:$readmem_enum_element_values,
        OptionalAttr<DictionaryAttr>:$sdf_log,
        OptionalAttr<DictionaryAttr>:$sdf_runtime,
        // IEEE 1800 13.4.1: casting a call to the void type uses the
        // function as a statement and discards its return value. The call
        // keeps its function semantics there, which 6.24.2 makes observable
        // for $cast: the function form reports a failed cast through its 0
        // result instead of raising the task form's run-time error.
        UnitAttr:$is_void_casted,
        // IEEE 1800-2023 36.9.1: a user-defined system task that a VPI
        // startup routine registers when the simulator starts.
        UnitAttr:$is_user_system_task
      ), [PredOpTrait<"builtin methods are system calls",
            CPred<"!getIsBuiltinMethod() || getIsSystemCall()">>]>;

class SlangNewClassExpressionASTNodeOp<string mnemonic>
    : SlangExpressionASTNodeOp<mnemonic, (ins
        BoolAttr:$is_super_class
      )>;

class SlangNewCovergroupExpressionASTNodeOp<string mnemonic>
    : SlangExpressionASTNodeOp<mnemonic, (ins
        I64Attr:$argument_count,
        OptionalAttr<DenseI64ArrayAttr>:$defaulted_arguments
      )>;

class SlangUnaryExpressionASTNodeOp<string mnemonic>
    : SlangExpressionASTNodeOp<mnemonic,
        (ins SlangUnaryOperator:$operator_kind)>;

class SlangBinaryExpressionASTNodeOp<string mnemonic>
    : SlangExpressionASTNodeOp<mnemonic,
        (ins SlangBinaryOperator:$operator_kind)>;

class SlangConditionalExpressionASTNodeOp<string mnemonic>
    : SlangExpressionASTNodeOp<mnemonic, (ins
        I64Attr:$condition_count,
        DenseI64ArrayAttr:$condition_pattern_flags
      )> {
  let hasVerifier = 1;
}

class SlangAssignmentExpressionASTNodeOp<string mnemonic>
    : SlangExpressionASTNodeOp<mnemonic, (ins
        SlangAssignmentKind:$assignment_kind,
        DefaultValuedAttr<BoolAttr, "false">:$has_timing_control,
        OptionalAttr<SlangBinaryOperator>:$operator_kind
      )>;

class SlangRangeSelectExpressionASTNodeOp<string mnemonic>
    : SlangExpressionASTNodeOp<mnemonic,
        (ins SlangRangeSelectionKind:$selection_kind)>;

class SlangStatementASTNodeOp<string mnemonic> : SlangASTNodeOp<mnemonic>;

class SlangForLoopStatementASTNodeOp<string mnemonic>
    : SlangASTNodeOp<mnemonic, [], (ins
        I64Attr:$initializer_count,
        BoolAttr:$has_condition,
        I64Attr:$step_count,
        DefaultValuedAttr<BoolAttr, "false">:$has_local_variables
      )> {
  let hasVerifier = 1;
}

class SlangForeachLoopStatementASTNodeOp<string mnemonic>
    : SlangASTNodeOp<mnemonic, [], (ins
        DictArrayAttr:$loop_dimensions
      )> {
  let hasVerifier = 1;
}

class SlangBlockStatementASTNodeOp<string mnemonic>
    : SlangASTNodeOp<mnemonic, [], (ins
        DefaultValuedAttr<SlangStatementBlockKind,
          "::talos::slangir::StatementBlockKind::Sequential">:$block_kind,
        OptionalAttr<SymbolRefAttr>:$block_symbol,
        OptionalAttr<StrAttr>:$block_path,
        // The authored spelling of block_path where it differs.
        OptionalAttr<StrAttr>:$block_display_path,
        OptionalAttr<UnitAttr>:$is_implicit_loop_scope
      )> {
  let hasVerifier = 1;
}

class SlangDisableStatementASTNodeOp<string mnemonic>
    : SlangASTNodeOp<mnemonic, [], (ins
        OptionalAttr<SymbolRefAttr>:$target_symbol,
        OptionalAttr<StrAttr>:$target_path,
        DefaultValuedAttr<BoolAttr, "false">:$is_hierarchical
      )>;

class SlangVariableDeclarationStatementASTNodeOp<string mnemonic>
    : SlangASTNodeOp<mnemonic, [], (ins
        SymbolRefAttr:$referenced_symbol,
        StrAttr:$referenced_path
      )>;

class SlangWaitOrderStatementASTNodeOp<string mnemonic>
    : SlangASTNodeOp<mnemonic, [], (ins
        DefaultValuedAttr<I64Attr, "0">:$event_count,
        DefaultValuedAttr<BoolAttr, "false">:$has_success_action,
        DefaultValuedAttr<BoolAttr, "false">:$has_failure_action
      )>;

class SlangEventTriggerStatementASTNodeOp<string mnemonic>
    : SlangASTNodeOp<mnemonic, [], (ins
        DefaultValuedAttr<BoolAttr, "false">:$is_nonblocking,
        DefaultValuedAttr<BoolAttr, "false">:$has_timing_control
      )>;

class SlangConditionalStatementASTNodeOp<string mnemonic>
    : SlangASTNodeOp<mnemonic, [], (ins
        SlangUniquePriorityCheck:$check_kind,
        I64Attr:$condition_count,
        DenseI64ArrayAttr:$condition_pattern_flags,
        BoolAttr:$has_else
      )> {
  let hasVerifier = 1;
}

class SlangCaseStatementASTNodeOp<string mnemonic>
    : SlangASTNodeOp<mnemonic, [], (ins
        SlangCaseCondition:$condition_kind,
        SlangUniquePriorityCheck:$check_kind,
        I64Attr:$item_count,
        DenseI64ArrayAttr:$item_label_counts,
        BoolAttr:$has_default
      )> {
  let hasVerifier = 1;
}

class SlangPatternCaseStatementASTNodeOp<string mnemonic>
    : SlangASTNodeOp<mnemonic, [], (ins
        SlangCaseCondition:$condition_kind,
        SlangUniquePriorityCheck:$check_kind,
        I64Attr:$item_count,
        DenseI64ArrayAttr:$item_filter_flags,
        BoolAttr:$has_default
      )> {
  let hasVerifier = 1;
}

class SlangRandCaseStatementASTNodeOp<string mnemonic>
    : SlangASTNodeOp<mnemonic, [], (ins I64Attr:$item_count)> {
  let hasVerifier = 1;
}

class SlangInsideExpressionASTNodeOp<string mnemonic>
    : SlangExpressionASTNodeOp<mnemonic, (ins I64Attr:$item_count)> {
  let hasVerifier = 1;
}

class SlangValueRangeExpressionASTNodeOp<string mnemonic>
    : SlangExpressionASTNodeOp<mnemonic,
        (ins SlangValueRangeKind:$range_kind)> {
  let hasVerifier = 1;
}

class SlangDistExpressionASTNodeOp<string mnemonic>
    : SlangExpressionASTNodeOp<mnemonic, (ins
        I64Attr:$item_count,
        DenseI64ArrayAttr:$item_has_weight,
        DenseI64ArrayAttr:$item_weight_kinds,
        BoolAttr:$has_default_weight,
        I64Attr:$default_weight_kind
      )>;

class SlangImmediateAssertionStatementASTNodeOp<string mnemonic>
    : SlangASTNodeOp<mnemonic, [SlangSemanticDeclarativeNode], (ins
        SlangAssertionKind:$assertion_kind,
        BoolAttr:$is_deferred,
        BoolAttr:$is_final,
        BoolAttr:$has_pass_action,
        BoolAttr:$has_fail_action
      )>;

class SlangConcurrentAssertionStatementASTNodeOp<string mnemonic>
    : SlangASTNodeOp<mnemonic, [SlangSemanticDeclarativeNode], (ins
        SlangAssertionKind:$assertion_kind,
        BoolAttr:$has_pass_action,
        BoolAttr:$has_fail_action,
        OptionalAttr<BoolAttr>:$is_procedural,
        OptionalAttr<BoolAttr>:$has_contextual_clock,
        OptionalAttr<BoolAttr>:$starts_on_current_clock,
        OptionalAttr<BoolAttr>:$is_static_time_zero_equivalent,
        OptionalAttr<SymbolRefAttr>:$default_clocking_symbol,
        OptionalAttr<StrAttr>:$default_clocking_path,
        BoolAttr:$has_default_disable
      )>;

class SlangProceduralCheckerStatementASTNodeOp<string mnemonic>
    : SlangASTNodeOp<mnemonic,
      [SlangSemanticDeclarativeNode, SlangVerifyProceduralCheckerMetadata], (ins
        I64Attr:$instance_count,
        SymbolRefArrayAttr:$instance_symbols,
        StrArrayAttr:$instance_paths
      )>;

class SlangProceduralAssignStatementASTNodeOp<string mnemonic>
    : SlangASTNodeOp<mnemonic, [], (ins BoolAttr:$is_force)>;
class SlangProceduralDeassignStatementASTNodeOp<string mnemonic>
    : SlangASTNodeOp<mnemonic, [], (ins BoolAttr:$is_release)>;
class SlangTimingASTNodeOp<string mnemonic>
    : SlangASTNodeOp<mnemonic, [SlangSemanticTimingNode]>;

class SlangDelay3TimingASTNodeOp<string mnemonic>
    : SlangASTNodeOp<mnemonic, [SlangSemanticTimingNode],
        (ins I64Attr:$delay_count)>;

class SlangSignalEventTimingASTNodeOp<string mnemonic>
    : SlangASTNodeOp<mnemonic,
        [SlangSemanticTimingNode, SlangCoverageClockingEventNode], (ins
        SlangEdgeKind:$edge_kind,
        BoolAttr:$has_iff
      )>;

class SlangEventListTimingASTNodeOp<string mnemonic>
    : SlangASTNodeOp<mnemonic,
        [SlangSemanticTimingNode, SlangCoverageClockingEventNode],
        (ins I64Attr:$event_count)>;

class SlangBlockEventListTimingASTNodeOp<string mnemonic>
    : SlangASTNodeOp<mnemonic,
        [SlangSemanticTimingNode, SlangCoverageBlockEventNode,
         SlangVerifyCoverageBlockEventMetadata],
        (ins SlangCoverageBlockEventKindArrayAttr:$event_kinds)>;

class SlangCoverageSelectASTNodeOp<string mnemonic, dag selectArgs = (ins),
                                    list<Trait> traits = []>
    : SlangASTNodeOp<mnemonic,
        !listconcat([SlangSemanticDeclarativeNode, SlangCoverageSelectorNode],
                    traits),
        !con((ins SymbolRefAttr:$enclosing_cross_symbol), selectArgs)>;

class SlangCoverageSelectConditionASTNodeOp<string mnemonic>
    : SlangCoverageSelectASTNodeOp<mnemonic, (ins
        SymbolRefAttr:$target_symbol,
        I64Attr:$intersect_count
      ), [SlangVerifyCoverageConditionSelectorMetadata]>;

class SlangCoverageSelectUnaryASTNodeOp<string mnemonic>
    : SlangCoverageSelectASTNodeOp<mnemonic,
        (ins SlangCoverageSelectUnaryOperator:$operator_kind),
        [SlangVerifyCoverageUnarySelectorMetadata]>;

class SlangCoverageSelectBinaryASTNodeOp<string mnemonic>
    : SlangCoverageSelectASTNodeOp<mnemonic,
        (ins SlangCoverageSelectBinaryOperator:$operator_kind),
        [SlangVerifyCoverageBinarySelectorMetadata]>;

class SlangCoverageSelectSetExprASTNodeOp<string mnemonic>
    : SlangCoverageSelectASTNodeOp<mnemonic, (ins BoolAttr:$has_matches),
        [SlangVerifyCoverageSetSelectorMetadata]>;

class SlangCoverageSelectWithASTNodeOp<string mnemonic>
    : SlangCoverageSelectASTNodeOp<mnemonic, (ins BoolAttr:$has_matches),
        [SlangVerifyCoverageWithSelectorMetadata]>;

class SlangCoverageSelectCrossIdASTNodeOp<string mnemonic>
    : SlangCoverageSelectASTNodeOp<mnemonic, (ins),
        [SlangVerifyCoverageCrossIdSelectorMetadata]>;
class SlangConstraintASTNodeOp<string mnemonic>
    : SlangASTNodeOp<mnemonic, [SlangSemanticDeclarativeNode]>;

class SlangConstraintListASTNodeOp<string mnemonic>
    : SlangASTNodeOp<mnemonic, [SlangSemanticDeclarativeNode], (ins I64Attr:$item_count)>;

class SlangExpressionConstraintASTNodeOp<string mnemonic>
    : SlangASTNodeOp<mnemonic, [SlangSemanticDeclarativeNode], (ins BoolAttr:$is_soft)>;

class SlangConditionalConstraintASTNodeOp<string mnemonic>
    : SlangASTNodeOp<mnemonic, [SlangSemanticDeclarativeNode], (ins BoolAttr:$has_else)>;

class SlangCountedConstraintASTNodeOp<string mnemonic>
    : SlangASTNodeOp<mnemonic, [SlangSemanticDeclarativeNode], (ins I64Attr:$item_count)>;

class SlangSolveBeforeConstraintASTNodeOp<string mnemonic>
    : SlangASTNodeOp<mnemonic, [SlangSemanticDeclarativeNode], (ins
        I64Attr:$solve_count,
        I64Attr:$after_count
      )>;

class SlangForeachConstraintASTNodeOp<string mnemonic>
    : SlangASTNodeOp<mnemonic, [SlangSemanticDeclarativeNode], (ins DictArrayAttr:$loop_dimensions)>;

class SlangAssertionASTNodeOp<string mnemonic, dag assertionArgs = (ins),
                              list<Trait> traits = []>
    : SlangASTNodeOp<mnemonic,
        !listconcat([SlangSemanticDeclarativeNode], traits), !con(
        (ins OptionalAttr<TypeAttr>:$semantic_type), assertionArgs)>;

class SlangSimpleAssertionASTNodeOp<string mnemonic>
    : SlangAssertionASTNodeOp<mnemonic, (ins
    BoolAttr:$is_null,
    BoolAttr:$has_repetition,
    OptionalAttr<SlangSequenceRepetitionKind>:$repetition_kind,
    OptionalAttr<I64Attr>:$repetition_min,
    OptionalAttr<I64Attr>:$repetition_max,
    BoolAttr:$repetition_is_unbounded,
    OptionalAttr<ArrayAttr>:$lexical_bounds
  ), [SlangVerifyRepetitionMetadata]>;

class SlangSequenceConcatAssertionASTNodeOp<string mnemonic>
    : SlangAssertionASTNodeOp<mnemonic, (ins DictArrayAttr:$delays),
        [SlangVerifyLexicalSequenceDelays]>;

class SlangSequenceWithMatchAssertionASTNodeOp<string mnemonic>
    : SlangAssertionASTNodeOp<mnemonic, (ins
    I64Attr:$match_item_count,
    BoolAttr:$has_repetition,
    OptionalAttr<SlangSequenceRepetitionKind>:$repetition_kind,
    OptionalAttr<I64Attr>:$repetition_min,
    OptionalAttr<I64Attr>:$repetition_max,
    BoolAttr:$repetition_is_unbounded,
    OptionalAttr<ArrayAttr>:$lexical_bounds
  ), [SlangVerifyRepetitionMetadata]>;

class SlangUnaryAssertionASTNodeOp<string mnemonic>
    : SlangAssertionASTNodeOp<mnemonic, (ins
    SlangAssertionUnaryOperator:$operator_kind,
    BoolAttr:$has_range,
    OptionalAttr<I64Attr>:$range_min,
    OptionalAttr<I64Attr>:$range_max,
    BoolAttr:$range_is_unbounded,
    OptionalAttr<ArrayAttr>:$lexical_bounds
  ), [SlangVerifySequenceRangeMetadata]>;

class SlangBinaryAssertionASTNodeOp<string mnemonic>
    : SlangAssertionASTNodeOp<mnemonic, (ins
        SlangAssertionBinaryOperator:$operator_kind,
        OptionalAttr<TypeAttr>:$operator_range
      )>;

class SlangMatchItemsAssertionASTNodeOp<string mnemonic>
    : SlangAssertionASTNodeOp<mnemonic, (ins I64Attr:$match_item_count)>;

class SlangStrongWeakAssertionASTNodeOp<string mnemonic>
    : SlangAssertionASTNodeOp<mnemonic,
        (ins SlangAssertionStrength:$strength)>;

class SlangAbortAssertionASTNodeOp<string mnemonic>
    : SlangAssertionASTNodeOp<mnemonic, (ins
    SlangAssertionAbortAction:$action,
    BoolAttr:$is_synchronous
  )>;

class SlangConditionalAssertionASTNodeOp<string mnemonic>
    : SlangAssertionASTNodeOp<mnemonic, (ins BoolAttr:$has_else)>;

class SlangCaseAssertionASTNodeOp<string mnemonic>
    : SlangAssertionASTNodeOp<mnemonic, (ins
    ArrayAttr:$item_group_sizes,
    BoolAttr:$has_default
  )>;

class SlangPatternASTNodeOp<string mnemonic, dag patternArgs = (ins)>
    : SlangASTNodeOp<mnemonic, [], patternArgs>;

class SlangReferencePatternASTNodeOp<string mnemonic,
                                     list<Trait> traits = []>
    : SlangASTNodeOp<mnemonic, traits, (ins
        SymbolRefAttr:$referenced_symbol,
        StrAttr:$referenced_path,
        OptionalAttr<I64Attr>:$field_ordinal,
        OptionalAttr<I64Attr>:$packed_offset
      )> {
  let hasVerifier = 1;
}

class SlangVariablePatternASTNodeOp<string mnemonic>
    : SlangReferencePatternASTNodeOp<mnemonic,
        [SlangPatternVariableNode]>;

class SlangTaggedPatternASTNodeOp<string mnemonic>
    : SlangReferencePatternASTNodeOp<mnemonic,
        [SlangTaggedPatternNode]>;

class SlangStructurePatternASTNodeOp<string mnemonic>
    : SlangPatternASTNodeOp<mnemonic,
        (ins DenseI64ArrayAttr:$field_ordinals)> {
  let hasVerifier = 1;
}

class SlangBinsASTNodeOp<string mnemonic>
    : SlangASTNodeOp<mnemonic, [SlangSemanticDeclarativeNode]>;
class SlangRandSeqASTNodeOp<string mnemonic>
    : SlangASTNodeOp<mnemonic, [SlangSemanticDeclarativeNode]>;

// Source declarations exist independently of any selected generic class
// specialization. Their default subtrees preserve original syntax semantics;
// they never carry an elaborated replacement for an unresolved parameter.
// A generic class's own lexical method identity does not depend on any
// specialization or require binding its signature or body.
// A nested declaration in an unspecialized class is a scope identity, not
// a class type. Its own source inventory never binds dependent signatures.
def SourceClassDefinitionSymbolOp
    : SlangSymbolTableASTNodeOp<"source.class_definition",
                                (ins BoolAttr:$is_abstract,
                                    BoolAttr:$is_interface, BoolAttr:$is_final,
                                    BoolAttr:$is_parameterized)> {
  let summary = "lexical nested class declaration without a specialization";
  let hasVerifier = 1;
}

def SourceClassPropertySymbolOp
    : SlangSymbolASTNodeOp<"sv.source.class_property", [], (ins
        SlangVariableLifetime:$lifetime,
        SlangVisibility:$member_visibility,
        SlangRandMode:$rand_mode,
        OptionalAttr<UnitAttr>:$is_const)> {
  let summary = "lexical generic class property without executable storage";
  let description = [{
    Owns exactly one source declared-type node. The declaration preserves its
    lexical identity and modifiers without binding a specialization or initializer.
  }];
  let hasVerifier = 1;
}

def SourceClassTypeAliasSymbolOp
    : SlangSymbolASTNodeOp<"sv.source.class_type_alias", [], (ins
        SlangVisibility:$member_visibility)> {
  let summary = "lexical generic class typedef without an effective target";
  let hasVerifier = 1;
}

def SourceDeclaredTypeOp
    : SlangASTNodeOp<"sv.source.declared_type", [],
        (ins TypeAttr:$semantic_type)> {
  let summary = "exact parameter-independent source declared type";
  let hasVerifier = 1;
}

def SourceDeclaredTypeReferenceOp
    : SlangASTNodeOp<"sv.source.declared_type_reference",
        [DeclareOpInterfaceMethods<SymbolUserOpInterface>],
        (ins FlatSymbolRefAttr:$declaration)> {
  let summary = "source declared type naming an exact preceding lexical type";
  let hasVerifier = 1;
}

def SourceUnavailableTypeOp
    : SlangASTNodeOp<"sv.source.unavailable_type", [],
        (ins StrAttr:$syntax)> {
  let summary = "source declared type awaiting structural import";
  let hasVerifier = 1;
}

def SourceClassExtendsOp
    : SlangASTNodeOp<"sv.source.class_extends",
                     [DeclareOpInterfaceMethods<SymbolUserOpInterface>],
                     (ins OptionalAttr<SymbolRefAttr>:$base_definition,
                         OptionalAttr<StrAttr>:$unavailable_base,
                         OptionalAttr<StrAttr>:$parameter_arguments,
                         OptionalAttr<StrAttr>:$constructor_arguments)> {
  let summary = "lexical class inheritance without choosing a specialization";
  let description = [{
    The base declaration is an exact source class symbol. An unresolved
    dependent base instead retains its source spelling in unavailable_base;
    exactly one representation is required. Explicit parameter and constructor
    argument syntax is retained separately until its source expression graph
    can be represented. An absent list is distinct from an unavailable one.
    The node has no effective type or elaborated body.
  }];
  let hasVerifier = 1;
}

def SourceParameterActualOp
    : SlangASTNodeOp<"sv.source.parameter_actual",
                     [DeclareOpInterfaceMethods<SymbolUserOpInterface>],
                     (ins SymbolRefAttr:$parameter, I64Attr:$ordinal,
                         OptionalAttr<UnitAttr>:$is_named,
                         OptionalAttr<UnitAttr>:$use_default,
                         OptionalAttr<StrAttr>:$unavailable_rhs)> {
  let summary = "an exact explicit scalar-instance parameter connection";
  let description = [{
    The source node belongs to the instantiating instance body. Its parameter
    names an exact nonlocal declaration in a directly instantiated child body.
    A supported original value/type is its single child. Unsupported syntax
    and named empty connections are explicit, without substituting an effective
    parameter value/type. Ordinals distinguish source assignment occurrences.
  }];
  let hasVerifier = 1;
}

def SourceClassParameterActualOp
    : SlangASTNodeOp<"sv.source.class_parameter_actual",
                     [DeclareOpInterfaceMethods<SymbolUserOpInterface>],
                     (ins SymbolRefAttr:$parameter,
                         OptionalAttr<UnitAttr>:$is_named,
                         OptionalAttr<UnitAttr>:$use_default,
                         OptionalAttr<StrAttr>:$unavailable_rhs)> {
  let summary = "an exact lexical class parameter connection";
  let description = [{
    The parameter is the exact nonlocal declaration of the referenced base.
    A supported explicit value or type is its single child. A named empty
    connection carries use_default and no child, preserving the original
    declaration default. An unsupported expression retains unavailable_rhs
    instead, without an effective value or type.
  }];
  let hasVerifier = 1;
}

def SourceClassConstraintSymbolOp
    : SlangSymbolASTNodeOp<"sv.source.class_constraint", [], (ins
        OptionalAttr<UnitAttr>:$is_static,
        OptionalAttr<UnitAttr>:$is_pure,
        OptionalAttr<UnitAttr>:$is_prototype,
        BoolAttr:$has_external_definition)> {
  let summary = "lexical normal constraint without a bound constraint body";
  let description = [{
    Owned by a lexical class definition, with an empty body and no
    semantic_type. The source position is the declaration or prototype
    position. has_external_definition records an exact out-of-block definition
    lookup without binding its constraint expressions.
  }];
  let hasVerifier = 1;
}

def SourceClassMethodSymbolOp
    : SlangSymbolASTNodeOp<"sv.source.class_method", [], (ins
        SlangSubroutineKind:$subroutine_kind,
        SlangVariableLifetime:$default_lifetime,
        SlangVisibility:$member_visibility,
        OptionalAttr<UnitAttr>:$is_static,
        OptionalAttr<UnitAttr>:$is_declared_virtual,
        OptionalAttr<UnitAttr>:$is_pure,
        OptionalAttr<UnitAttr>:$is_constructor,
        OptionalAttr<UnitAttr>:$is_extern,
        OptionalAttr<BoolAttr>:$source_virtuality)> {
  let summary = "lexical generic-class method without an effective signature";
  let description = [{
    Owned by a lexical class definition, with an empty body and no
    semantic_type. The symbol preserves declaration identity and source-only
    modifiers; it does not designate a specialized executable method.
  }];
  let hasVerifier = 1;
}

def SourceTypeParameterSymbolOp
    : SlangSymbolASTNodeOp<"sv.source.type_parameter", [],
        (ins OptionalAttr<UnitAttr>:$is_local_param)> {
  let summary = "unresolved lexical type parameter of a generic class";
  let description = [{
    The direct parent is a lexical class definition. semantic_type is absent;
    the symbol itself is the unresolved typespec (IEEE 1800 37.25 detail
    11). Its body contains zero or one original type default. An empty body
    means there was no default, while an unsupported-default child preserves
    the distinct case where a source default has no structural import yet.
  }];
  let hasVerifier = 1;
}

def SourceValueParameterSymbolOp
    : SlangSymbolASTNodeOp<"sv.source.value_parameter", [],
        (ins OptionalAttr<UnitAttr>:$is_local_param)> {
  let summary = "lexical value parameter without an effective specialization";
  let description = [{
    Directly owned by a generic class definition. Its body contains at most
    one original default node; no semantic_type or elaborated value is bound.
  }];
  let hasVerifier = 1;
}

def SourceValueDefaultOp
    : SlangASTNodeOp<"sv.source.value_default"> {
  let summary = "original value-parameter default expression";
  let description = [{
    Owns exactly one typed source expression, independently of the effective
    parameter initializer and its overrides. Integer literal nodes retain their
    self-determined semantic types; references and operators remain unbound.
  }];
  let hasVerifier = 1;
}

def SourceParameterReferenceOp
    : SlangASTNodeOp<"sv.source.parameter_reference",
        [DeclareOpInterfaceMethods<SymbolUserOpInterface>],
        (ins FlatSymbolRefAttr:$parameter)> {
  let summary = "exact preceding value parameter in an original default";
  let hasVerifier = 1;
}

def SourceUnaryExpressionOp
    : SlangASTNodeOp<"sv.source.unary_expression", [],
        (ins SlangUnaryOperator:$operator_kind)> {
  let summary = "unbound pure unary operation in an original default";
  let hasVerifier = 1;
}

def SourceBinaryExpressionOp
    : SlangASTNodeOp<"sv.source.binary_expression", [],
        (ins SlangBinaryOperator:$operator_kind)> {
  let summary = "unbound binary operation in an original default";
  let hasVerifier = 1;
}

def SourceConditionalExpressionOp
    : SlangASTNodeOp<"sv.source.conditional_expression"> {
  let summary = "unbound conditional operation in an original default";
  let description = [{
    Owns the condition, true expression, and false expression in source order.
    None of the branches is selected or evaluated during source import.
  }];
  let hasVerifier = 1;
}

def SourceTypeDefaultOp
    : SlangASTNodeOp<"sv.source.type_default", [],
        (ins TypeAttr:$semantic_type)> {
  let summary = "parameter-independent original type default";
  let description = [{
    An exact concrete source type, without evaluating a class specialization.
    The existing vpi_typedef_layers metadata may retain alias spelling. This
    node has an empty body and is owned by a source type parameter.
  }];
  let hasVerifier = 1;
}

def SourceTypeReferenceDefaultOp
    : SlangASTNodeOp<"sv.source.type_reference_default",
        [DeclareOpInterfaceMethods<SymbolUserOpInterface>],
        (ins FlatSymbolRefAttr:$parameter)> {
  let summary = "original default naming a preceding lexical type parameter";
  let description = [{
    The symbol reference names the exact preceding source type parameter in
    the same generic class. This node does not bind or resolve that parameter.
    It has an empty body and is owned by another source type parameter.
  }];
  let hasVerifier = 1;
}

def SourceUnsupportedDefaultOp
    : SlangASTNodeOp<"sv.source.unsupported_default", [],
        (ins StrAttr:$syntax, StrAttr:$reason)> {
  let summary = "present original default awaiting structural import";
  let description = [{
    Preserves a present default separately from an absent default without
    fabricating its value or type. Only unsupported nodes retain source text;
    supported defaults use typed operations. The body is empty.
  }];
  let hasVerifier = 1;
}

def LetTemplateOp : SlangASTNodeOp<"sv.source.let_template"> {
  let summary = "lexical let body or dependent formal default";
  let hasVerifier = 1;
}

def LetFormalReferenceOp
    : SlangASTNodeOp<"sv.source.let_formal_ref",
        [DeclareOpInterfaceMethods<SymbolUserOpInterface>],
        (ins FlatSymbolRefAttr:$formal)> {
  let summary = "unsubstituted reference to an exact let formal";
  let hasVerifier = 1;
}

def SourceConcatenationOp
    : SlangASTNodeOp<"sv.source.concatenation", [], (ins UnitAttr:$replicated)> {
  let summary = "unbound concatenation in a let template";
  let description = [{
    Owns the operands in source order. A replication prepends its multiplier
    to the joined operands.
  }];
  let hasVerifier = 1;
}

def AssertionBodyOp
    : SlangASTNodeOp<"sv.source.assertion_body",
        [HasParent<"::mlir::ModuleOp">, SlangLexicalAssertionBody],
        (ins SymbolRefAttr:$declaration)> {
  let summary = "lexical body of a sequence or property declaration";
  let description = [{
    Owns the written body independently of executable assertion instances.
    Kept at module level so lowering can isolate this metadata.
  }];
}

#endif // TALOS_DIALECT_SLANG_SLANGOPSBASE_TD
