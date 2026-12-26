// RUN: talos-opt %s --pass-pipeline='builtin.module(talos-sim-prepare-unit-lowering,simulation.design(simulation.func(talos-sim-lower-unit)))' | FileCheck %s

// IEEE 1800-2023 9.6.2, 14.10. Both ordinary waits resume on posedge,
// but disable can resume at the block exit in a step with no edge.
// CHECK: simulation.suspend.edge posedge
// CHECK: simulation.control.boundary {{.*}} resume ^[[EXIT:bb[0-9]+]] body ^[[BODY:bb[0-9]+]]
// CHECK: ^[[EXIT]]:
// CHECK: simulation.clocking_block_event.pending posedge
// CHECK: ^[[BODY]]:
// CHECK: simulation.suspend.edge posedge

!bit = !talos.integral<1, false, false, 0 : 0, bit>
module {
  simulation.design @design {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design hierarchy "top.clk"
    simulation.code_unit.decl 1 in 0 initial hierarchy "top.waiter"
    simulation.func @waiter(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clk: !simulation.ref<i1> {simulation.capture_kind = 3 : i32,
                                  simulation.descriptor_id = 0 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 1 : i64}> attributes {
          simulation.bindings = [#simulation.argument_binding<path = "top.clk",
              argument = 1, kind = direct, copyOut = false>]
        } {
      talos.sv.statement.timed <{node_id = 1 : i64}> {
        talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 2 : i64}> {
          talos.sv.expression.named_value <{node_id = 3 : i64, referenced_path = "top.clk", referenced_symbol = @clk, semantic_type = !bit}> {}
        }
        talos.sv.statement.empty <{node_id = 4 : i64}> {}
      }
      talos.sv.statement.block <{block_path = "top.blk", block_symbol = @blk, node_id = 5 : i64}>
          attributes {simulation.control_target_id = 1 : i64, simulation.resumable_control_target} {
        talos.sv.statement.timed <{node_id = 6 : i64}> {
          talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 7 : i64}> {
            talos.sv.expression.named_value <{node_id = 8 : i64, referenced_path = "top.clk", referenced_symbol = @clk, semantic_type = !bit}> {}
          }
          talos.sv.statement.empty <{node_id = 9 : i64}> {}
        }
      }
      talos.sv.statement.timed <{node_id = 10 : i64}> {
        talos.sv.timing.signal_event <{edge_kind = 0 : i32, has_iff = false, node_id = 11 : i64}> {
          talos.sv.expression.arbitrary_symbol <{node_id = 12 : i64, referenced_path = "top.cb", referenced_symbol = @cb, semantic_type = !talos.void}>
              attributes {clocking_block_event, clocking_event_edge = 1 : i32, clocking_event_path = "top.clk", clocking_event_symbol = @clk} {}
        }
        talos.sv.statement.empty <{node_id = 13 : i64}> {}
      }
      simulation.return
    }
  }
}
