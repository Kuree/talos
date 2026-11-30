// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=3' -o /dev/null
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=3' '--encode-talos-sim-to-bytecode=vpi=off' -o /dev/null

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 5 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
        talos.sv.symbol.clocking_block @s6.gcb <{hierarchical_name = "top.gcb", is_default = false, is_global = true, name = "gcb", node_id = 6 : i64}> {}
        talos.sv.symbol.procedural_block @s7 <{hierarchical_name = "top", node_id = 7 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 8 : i64}> {
            talos.sv.timing.signal_event <{edge_kind = 0 : i32, has_iff = false, node_id = 9 : i64}> {
              talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "$global_clock", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 10 : i64, semantic_type = !talos.event, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {clocking_block_event, clocking_event_edge = 1 : i32, clocking_event_path = "top.clk", clocking_event_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, is_signed = false} {}
            }
            talos.sv.statement.empty <{node_id = 11 : i64}> {}
          }
        }
      }
    }
  }
}

// IEEE 1800-2023 14.14, 16.5.2: $global_clock names the event expression of
// its resolved global clocking declaration. The declared edge wins over the
// call expression's surface event type and the enclosing event's change edge,
// and the procedure resumes as it would on that expression, in its own region,
// not after the Observed region as on the clocking block event (14.10). A
// wait with no resume region starts its attribute list with the schedule
// markers.
// CHECK: simulation.context.storage
// CHECK: simulation.suspend.edge posedge %{{.+}} to ^{{.+}} {schedule.procedural_event_wait
// CHECK-NOT: talos.sv.
