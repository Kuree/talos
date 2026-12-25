// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

//   global clocking gc @(posedge clk); endclocking
//   always @($global_clock iff p[0-:2]) n++;    // p is a net
//
// $global_clock names the event of its clocking block (IEEE 1800-2023 14.14).
// Its condition names a bit outside of the net, which reads as x (11.5.1), so
// it is evaluated when the event happens (9.4.2.3) as for any other event. The
// procedure resumes in its own region.

// CHECK: simulation.suspend.observe
// CHECK-SAME: conditions 1 edges [1] indices [0] to ^{{[^ ]+}} <{site = #schedule.continuation<id = {{[0-9]+}}>}>

module {
  talos.sv.symbol.definition @s0.gc_iff <{definition_kind = 0 : i32, hierarchical_name = "gc_iff", name = "gc_iff", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {}
    talos.sv.symbol.instance @s3.gc_iff <{hierarchical_name = "gc_iff", is_uninstantiated = false, name = "gc_iff", node_id = 3 : i64, referenced_path = "gc_iff", referenced_symbol = @s0.gc_iff}> {
      talos.sv.symbol.instance_body @s4.gc_iff <{hierarchical_name = "gc_iff", name = "gc_iff", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.clk <{hierarchical_name = "gc_iff.clk", lifetime = 1 : i32, name = "clk", node_id = 5 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {}
        talos.sv.symbol.net @s6.p <{hierarchical_name = "gc_iff.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 6 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {}
        talos.sv.symbol.variable @s7.n <{hierarchical_name = "gc_iff.n", lifetime = 1 : i32, name = "n", node_id = 7 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        talos.sv.symbol.clocking_block @s8.gc <{hierarchical_name = "gc_iff.gc", is_default = false, is_global = true, name = "gc", node_id = 8 : i64}> {
          talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 9 : i64}> {
            talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "gc_iff.clk", referenced_symbol = @s1.$root::@s3.gc_iff::@s4.gc_iff::@s5.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {}
          }
        }
        talos.sv.symbol.procedural_block @s9 <{hierarchical_name = "gc_iff", node_id = 11 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 12 : i64}> {
            talos.sv.timing.signal_event <{edge_kind = 0 : i32, has_iff = true, node_id = 13 : i64}> {
              talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "$global_clock", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 14 : i64, semantic_type = !talos.event, subroutine_kind = 0 : i32, system_library_cell = "work.gc_iff", system_scope_path = "gc_iff", system_scope_symbol = @s1.$root::@s3.gc_iff::@s4.gc_iff}> attributes {clocking_block_event, clocking_event_edge = 1 : i32, clocking_event_path = "gc_iff.clk", clocking_event_symbol = @s1.$root::@s3.gc_iff::@s4.gc_iff::@s5.clk, is_signed = false} {}
              talos.sv.expression.range_select <{node_id = 15 : i64, selection_kind = 2 : i32, semantic_type = !talos.ranged_packed_array<0 : -1 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "gc_iff.p", referenced_symbol = @s1.$root::@s3.gc_iff::@s4.gc_iff::@s6.p, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {}
                talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 17 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 18 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 19 : i64}> {
              talos.sv.expression.unary_op <{node_id = 20 : i64, operator_kind = 12 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "gc_iff.n", referenced_symbol = @s1.$root::@s3.gc_iff::@s4.gc_iff::@s7.n, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
              }
            }
          }
        }
      }
    }
  }
}
