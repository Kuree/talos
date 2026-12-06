// RUN: not talos-opt %s '--lower-talos-to-sim=opt-level=0' -o /dev/null 2>&1 | FileCheck %s

// A range can create several endpoints for a single expect attempt. Match
// calls cannot be flattened into those alternatives because each match has
// its own Reactive call (IEEE 1800-2023 16.11, lrm-2023.txt:28568–28576).
// CHECK: error: branching expect requires at most one outer first_match and does not support match items

!bit = !talos.integral<1, false, false, 0 : 0, bit>

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> attributes {simulation.vpi_unconn_drive = 1 : i32} {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {simulation.vpi_cell_instance = false, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s5.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 5 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @s6.a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 6 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @s7.b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 7 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.subroutine @s8.note <{hierarchical_name = "top.note", name = "note", node_id = 8 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 9 : i64}> {}
        }
        talos.sv.symbol.procedural_block @s9 <{hierarchical_name = "top", node_id = 10 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 5 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, is_procedural = true, node_id = 11 : i64}> attributes {simulation.vpi_assertion_clock_origin = false} {
            talos.sv.assertion.clocking <{node_id = 12 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 13 : i64}> {
                talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !bit}> attributes {is_signed = false} {}
              }
              talos.sv.assertion.sequence_concat <{delays = [{is_unbounded = false, max = 0 : i64, min = 0 : i64}, {is_unbounded = false, max = 2 : i64, min = 1 : i64}], node_id = 15 : i64}> {
                talos.sv.assertion.sequence_with_match <{has_repetition = false, match_item_count = 1 : i64, node_id = 16 : i64, repetition_is_unbounded = false}> {
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 17 : i64, repetition_is_unbounded = false}> {
                    talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !bit}> attributes {is_signed = false} {}
                  }
                  talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "note", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 19 : i64, referenced_path = "top.note", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.note, semantic_type = !talos.void, subroutine_kind = 0 : i32}> attributes {is_signed = false} {}
                }
                talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 20 : i64, repetition_is_unbounded = false}> {
                  talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.b, semantic_type = !bit}> attributes {is_signed = false} {}
                }
              }
            }
            talos.sv.statement.empty <{node_id = 22 : i64}> {}
          }
        }
      }
    }
  }
}
