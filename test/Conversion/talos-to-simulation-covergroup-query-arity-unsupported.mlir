// RUN: not talos-opt %s '--lower-talos-to-sim=opt-level=0' 2>&1 | FileCheck %s

module {
  talos.sv.symbol.definition @m <{definition_kind = 0 : i32, hierarchical_name = "m", name = "m", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @i <{hierarchical_name = "m", is_uninstantiated = false, name = "m", node_id = 3 : i64, referenced_path = "m", referenced_symbol = @m}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "m", name = "m", node_id = 4 : i64}> {
        talos.sv.type.covergroup_type @cg <{constructor_argument_count = 0 : i64, constructor_formals = [], coverage_event_kind = 0 : i32, has_coverage_event = false, hierarchical_name = "m.cg", name = "cg", node_id = 8 : i64, sample_formal_count = 0 : i64, sample_formals = [], semantic_type = !talos.covergroup_handle<@root::@body::@cg>}> {
          talos.sv.symbol.covergroup_body @s9 <{hierarchical_name = "m.cg", node_id = 9 : i64, option_count = 0 : i64}> {
            talos.sv.symbol.subroutine @get_inst_coverage <{hierarchical_name = "m.cg.get_inst_coverage", is_builtin, name = "get_inst_coverage", node_id = 21 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>, !talos.integral<32, true, false, 31 : 0, int>) -> !talos.real, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            }
            talos.sv.symbol.coverpoint @cp <{expression_roles = [0 : i32], has_iff = false, hierarchical_name = "m.cg.cp", name = "cp", node_id = 33 : i64, option_count = 0 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> {
              talos.sv.expression.integer_literal <{constant_value = "0", node_id = 999 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> {
              }
              talos.sv.symbol.coverage_bin @one <{bins_kind = 0 : i32, child_roles = array<i64: 5>, has_iff = false, has_number_of_bins = false, has_set_coverage = false, has_with = false, hierarchical_name = "m.cg.cp.one", is_array = false, is_default = false, is_default_sequence = false, is_wildcard = false, name = "one", node_id = 54 : i64, transition_range_has_repeat_from = array<i64>, transition_range_has_repeat_to = array<i64>, transition_range_item_counts = array<i64>, transition_range_repeat_kinds = array<i64>, transition_set_count = 0 : i64, transition_set_range_counts = array<i64>, value_count = 1 : i64}> {
                talos.sv.expression.integer_literal <{constant_value = "1", node_id = 55 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                }
              }
            }
          }
        }
        talos.sv.symbol.variable @c <{hierarchical_name = "m.c", lifetime = 1 : i32, name = "c", node_id = 57 : i64, semantic_type = !talos.covergroup_handle<@root::@body::@cg>}> {
        }
        talos.sv.symbol.procedural_block @s37 <{hierarchical_name = "m", node_id = 59 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 60 : i64}> {
            talos.sv.statement.list <{node_id = 61 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 66 : i64}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 67 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.m", system_scope_path = "m", system_scope_symbol = @root::@i::@body}> {
                  talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "get_inst_coverage", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 1>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = true, is_super_class = false, is_system_call = false, node_id = 69 : i64, referenced_path = "m.cg.get_inst_coverage", referenced_symbol = @root::@i::@body::@cg::@s9::@get_inst_coverage, semantic_type = !talos.real, subroutine_kind = 0 : i32}> {
                    talos.sv.expression.named_value <{node_id = 70 : i64, referenced_path = "m.c", referenced_symbol = @root::@i::@body::@c, semantic_type = !talos.covergroup_handle<@root::@body::@cg>}> {
                    }
                  }
                }
              }
            }
          }
        }
      }
    }
  }
}

// CHECK: coverage queries require either zero or two output arguments
