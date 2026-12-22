// RUN: talos-opt %s --talos-sim-prepare | FileCheck %s

// IEEE 1800-2023 19.5: the bins of a covergroup are evaluated when it is
// constructed. The initializer of `c` constructs the group and samples
// nothing, so it binds the parameter that the bins name, but not the variable
// that the coverpoint reads.
// CHECK: simulation.func private {{.*}}entry_kind = 8
// CHECK-NOT: path = "top.v"
// CHECK-SAME: #simulation.constant_binding<path = "top.P", value = #simulation.frozen_constant<value = [5 : i32, 0 : i32], isSigned = true> : i32>
// CHECK-NOT: path = "top.v"
// CHECK-SAME: simulation.hierarchical_name = "top.c"

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @anon <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @top_3 <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @top}> {
      talos.sv.symbol.instance_body @top_4 <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> {
        talos.sv.symbol.parameter @P <{constant_value = "5", hierarchical_name = "top.P", is_local_param, name = "P", node_id = 5 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          talos.sv.expression.integer_literal <{constant_value = "5", is_declared_unsized = true, node_id = 6 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
          }
        }
        talos.sv.symbol.variable @v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 10 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {
        }
        talos.sv.type.covergroup_type @cg <{constructor_argument_count = 0 : i64, constructor_formals = [], coverage_event_kind = 0 : i32, has_coverage_event = false, hierarchical_name = "top.cg", name = "cg", node_id = 11 : i64, sample_formal_count = 0 : i64, sample_formals = [], semantic_type = !talos.covergroup_handle<@root::@top_4::@cg>}> {
          talos.sv.symbol.covergroup_body @anon_8 <{hierarchical_name = "top.cg", node_id = 12 : i64, option_count = 0 : i64}> {
            talos.sv.symbol.coverpoint @v_22 <{expression_roles = [0 : i32], has_iff = false, hierarchical_name = "top.cg.v", name = "v", node_id = 36 : i64, option_count = 0 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
              talos.sv.expression.conversion <{node_id = 37 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_implicit = true, is_signed = false} {
                talos.sv.expression.named_value <{node_id = 38 : i64, referenced_path = "top.v", referenced_symbol = @root::@top_3::@top_4::@v, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                }
              }
              talos.sv.symbol.coverage_bin @b <{bins_kind = 0 : i32, child_roles = array<i64: 5>, has_iff = false, has_number_of_bins = false, has_set_coverage = false, has_with = false, hierarchical_name = "top.cg.v.b", is_array = false, is_default = false, is_default_sequence = false, is_wildcard = false, name = "b", node_id = 57 : i64, transition_range_has_repeat_from = array<i64>, transition_range_has_repeat_to = array<i64>, transition_range_item_counts = array<i64>, transition_range_repeat_kinds = array<i64>, transition_set_count = 0 : i64, transition_set_range_counts = array<i64>, value_count = 1 : i64}> {
                talos.sv.expression.conversion <{node_id = 58 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {folded_constant = "4'b101", is_implicit = true, is_signed = false} {
                  talos.sv.expression.conversion <{node_id = 59 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> attributes {folded_constant = "5", is_implicit = true, is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 60 : i64, referenced_path = "top.P", referenced_symbol = @root::@top_3::@top_4::@P, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {folded_constant = "5", is_signed = true} {
                    }
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.variable @c <{hierarchical_name = "top.c", lifetime = 1 : i32, name = "c", node_id = 61 : i64, semantic_type = !talos.covergroup_handle<@root::@top_4::@cg>}> {
          talos.sv.expression.new_covergroup <{argument_count = 0 : i64, defaulted_arguments = array<i64>, node_id = 62 : i64, semantic_type = !talos.covergroup_handle<@root::@top_4::@cg>}> attributes {is_signed = false} {
          }
        }
      }
    }
  }
}
