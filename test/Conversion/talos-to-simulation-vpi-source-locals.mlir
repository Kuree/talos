// RUN: talos-opt %s '--lower-talos-to-sim=vpi=full instrument-vpi-frames=true opt-level=0' -o %t.mlir
// RUN: env TALOS_TEST_INPUT=%t.mlir %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.SourceAutomaticLocals
// RUN: talos-opt %s '--lower-talos-to-sim=vpi=full instrument-vpi-frames=true opt-level=3' -o %t.opt.mlir
// RUN: env TALOS_TEST_INPUT=%t.opt.mlir %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.SourceAutomaticLocals
// Automatic formals and nested unnamed scopes are observed through compiler
// inserted bindings; the callback never supplies frame or storage identities.
!word = !talos.integral<32, true, false, 31 : 0, int>
!bit = !talos.integral<2, false, false, 1 : 0, bit>
!signed_base = !talos.integral<9, true, true, 8 : 0, logic>
!state = !talos.enum<"state_t", !signed_base>
!anon = !talos.enum<"anonymous", !bit>
module attributes {llvm.target_triple = "x86_64-unknown-linux-gnu", llvm.data_layout = "e-m:e-p270:32:32-p271:32:32-p272:64:64-i64:64-f80:128-n8:16:32:64-S128"} {
  talos.sv.symbol.definition @def <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "$root", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @cu <{hierarchical_name = "$unit", node_id = 2 : i64}> {
      // Both alias representations share the same numeric typespec namespace.
      // The deferred omitted type below must not renumber around this alias.
      talos.sv.symbol.generic_class_def @g <{hierarchical_name = "G", name = "G", node_id = 2000 : i64, is_interface = false, specialization_count = 0 : i64}> {
        talos.sv.source.type_parameter @t <{hierarchical_name = "G::T", name = "T", node_id = 2001 : i64}> {}
        talos.sv.source.class_type_alias @a <{hierarchical_name = "G::A", name = "A", node_id = 2002 : i64, member_visibility = 0 : i32}> {
          talos.sv.source.declared_type_reference <{node_id = 2003 : i64, declaration = @t}> {}
        }
        talos.sv.source.class_type_alias @word <{hierarchical_name = "G::Word", name = "Word", node_id = 2004 : i64, member_visibility = 0 : i32}> {
          talos.sv.source.declared_type <{node_id = 2005 : i64, semantic_type = !word}> {}
        }
      }
      talos.sv.symbol.generic_class_def @derived <{hierarchical_name = "Derived", name = "Derived", node_id = 2010 : i64, is_interface = false, specialization_count = 0 : i64}> {
        talos.sv.source.class_extends <{node_id = 2011 : i64, base_definition = @root::@cu::@g}> {}
      }
    }
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @def}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> {
        talos.sv.symbol.subroutine @probe <{dpi_c_identifier = "frame_local_probe", hierarchical_name = "top.probe", is_dpi_context, is_dpi_import, name = "probe", node_id = 3000 : i64, semantic_type = !talos.subroutine<() -> !word, false>, subroutine_kind = 0 : i32}> {}
        talos.sv.symbol.subroutine @work <{default_lifetime = 0 : i32, hierarchical_name = "top.work", name = "work", node_id = 5 : i64, semantic_type = !talos.subroutine<(!word) -> !talos.void, false>, subroutine_kind = 0 : i32}> {
          talos.sv.statement.block <{block_symbol = @root::@top::@body::@work::@block, node_id = 6 : i64}> {
            talos.sv.statement.list <{node_id = 7 : i64}> {
              talos.sv.statement.variable_declaration <{node_id = 8 : i64, referenced_path = "top.work.state", referenced_symbol = @root::@top::@body::@work::@block::@state}> {
                    talos.sv.expression.integer_literal <{constant_value = "9'sb111111110", node_id = 3010 : i64, semantic_type = !signed_base}> attributes {is_signed = true} {}
                  }
              talos.sv.statement.block <{block_symbol = @root::@top::@body::@work::@block::@block, node_id = 9 : i64}> {
                talos.sv.statement.list <{node_id = 10 : i64}> {
                  talos.sv.statement.variable_declaration <{node_id = 11 : i64, referenced_path = "top.work.value", referenced_symbol = @root::@top::@body::@work::@block::@block::@value}> {
                    talos.sv.expression.named_value <{node_id = 3011 : i64, referenced_path = "top.work.seed", referenced_symbol = @root::@top::@body::@work::@seed, semantic_type = !word}> attributes {is_signed = true} {}
                  }
                  talos.sv.statement.variable_declaration <{node_id = 12 : i64, referenced_path = "top.work.anonymous", referenced_symbol = @root::@top::@body::@work::@block::@block::@anonymous}> {
                    talos.sv.expression.integer_literal <{constant_value = "2'b10", node_id = 3012 : i64, semantic_type = !bit}> attributes {is_signed = false} {}
                  }
                  talos.sv.statement.expression_statement <{node_id = 3020 : i64}> {
                    talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "probe", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 3021 : i64, referenced_path = "top.probe", referenced_symbol = @root::@top::@body::@probe, semantic_type = !word, subroutine_kind = 0 : i32}> {}
                  }
                  talos.sv.statement.expression_statement <{node_id = 3022 : i64}> {
                    talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 3023 : i64, semantic_type = !word}> attributes {is_signed = true} {
                      talos.sv.expression.named_value <{node_id = 3024 : i64, referenced_path = "top.work.value", referenced_symbol = @root::@top::@body::@work::@block::@block::@value, semantic_type = !word}> attributes {is_signed = true} {}
                      talos.sv.expression.binary_op <{node_id = 3025 : i64, operator_kind = 0 : i32, semantic_type = !word}> attributes {is_signed = true} {
                        talos.sv.expression.named_value <{node_id = 3026 : i64, referenced_path = "top.work.seed", referenced_symbol = @root::@top::@body::@work::@seed, semantic_type = !word}> attributes {is_signed = true} {}
                        talos.sv.expression.integer_literal <{constant_value = "11", node_id = 3027 : i64, semantic_type = !word}> attributes {is_signed = true} {}
                      }
                    }
                  }
                  talos.sv.statement.expression_statement <{node_id = 3028 : i64}> {
                    talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "probe", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 3029 : i64, referenced_path = "top.probe", referenced_symbol = @root::@top::@body::@probe, semantic_type = !word, subroutine_kind = 0 : i32}> {}
                  }
                }
              }
            }
          }
          talos.sv.symbol.formal_argument @seed <{direction = 0 : i32, hierarchical_name = "top.work.seed", lifetime = 0 : i32, name = "seed", node_id = 3001 : i64, semantic_type = !word}> {}
          // A lexical block retained after an unsupported/eliminated statement
          // has no statement identity. Its static storage must still lower,
          // without a dangling reference to a deferred block typedef.
          talos.sv.symbol.statement_block @unretained <{block_kind = 0 : i32, hierarchical_name = "top.work", node_id = 1000 : i64}> {
            talos.sv.type.type_alias @hidden_t <{hierarchical_name = "top.work.hidden_t", name = "hidden_t", node_id = 1001 : i64, semantic_type = !word}> attributes {vpi_typedef_layers = [{aliases = [@root::@top::@body::@work::@unretained::@hidden_t], path = array<i64>}]} {}
            talos.sv.symbol.variable @hidden <{hierarchical_name = "top.work.hidden", name = "hidden", node_id = 1002 : i64, lifetime = 1 : i32, semantic_type = !word}> attributes {vpi_typedef_layers = [{aliases = [@root::@top::@body::@work::@unretained::@hidden_t], path = array<i64>}]} {}
          }
          talos.sv.type.type_alias @same <{hierarchical_name = "top.work.same_t", name = "same_t", node_id = 13 : i64, semantic_type = !word}> attributes {vpi_typedef_layers = [{aliases = [@root::@top::@body::@work::@same], path = array<i64>}]} {}
          talos.sv.symbol.statement_block @block <{block_kind = 0 : i32, hierarchical_name = "top.work", node_id = 14 : i64}> {
            talos.sv.type.type_alias @same <{hierarchical_name = "top.work.same_t", name = "same_t", node_id = 15 : i64, semantic_type = !state}> attributes {vpi_source_type_identity = 100 : i64, vpi_typedef_layers = [{aliases = [@root::@top::@body::@work::@block::@same], path = array<i64>}]} {}
            talos.sv.symbol.enum_value @a <{constant_value = "9'sb111111110", hierarchical_name = "top.work.A.dot", name = "A.dot", node_id = 16 : i64, semantic_type = !state}> attributes {vpi_source_type_identity = 100 : i64} {}
            talos.sv.symbol.variable @state <{hierarchical_name = "top.work.state", name = "state", node_id = 17 : i64, semantic_type = !state}> attributes {vpi_source_type_identity = 100 : i64, vpi_typedef_layers = [{aliases = [@root::@top::@body::@work::@block::@same], path = array<i64>}]} {}
            talos.sv.symbol.statement_block @block <{block_kind = 0 : i32, hierarchical_name = "top.work", node_id = 18 : i64}> {
              talos.sv.type.type_alias @same <{hierarchical_name = "top.work.same_t", name = "same_t", node_id = 19 : i64, semantic_type = !word}> attributes {vpi_typedef_layers = [{aliases = [@root::@top::@body::@work::@block::@block::@same], path = array<i64>}]} {}
              talos.sv.symbol.variable @value <{hierarchical_name = "top.work.value", name = "value", node_id = 20 : i64, semantic_type = !word}> attributes {vpi_typedef_layers = [{aliases = [@root::@top::@body::@work::@block::@block::@same], path = array<i64>}]} {}
              talos.sv.symbol.enum_value @b <{constant_value = "2'b10", hierarchical_name = "top.work.B", name = "B", node_id = 21 : i64, semantic_type = !anon}> attributes {vpi_source_type_identity = 101 : i64} {}
              talos.sv.symbol.variable @anonymous <{hierarchical_name = "top.work.anonymous", name = "anonymous", node_id = 22 : i64, semantic_type = !anon}> attributes {vpi_source_type_identity = 101 : i64} {}
            }
          }
        }
        talos.sv.symbol.procedural_block @initial <{hierarchical_name = "top", node_id = 23 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.list <{node_id = 3030 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 3031 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "work", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 3032 : i64, referenced_path = "top.work", referenced_symbol = @root::@top::@body::@work, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
                talos.sv.expression.integer_literal <{constant_value = "23", node_id = 3033 : i64, semantic_type = !word}> attributes {is_signed = true} {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 3034 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "work", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 3035 : i64, referenced_path = "top.work", referenced_symbol = @root::@top::@body::@work, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
                talos.sv.expression.integer_literal <{constant_value = "47", node_id = 3036 : i64, semantic_type = !word}> attributes {is_signed = true} {}
              }
            }
          }
        }
      }
    }
  }
}
