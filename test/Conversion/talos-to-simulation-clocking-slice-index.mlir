// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s --implicit-check-not=simulation.ref.alloc

// IEEE 1800-2023 14.15, 9.6.2. In forever @(posedge cb.v[idx][col]),
// pass idx directly and allocate one cell for col before the loop. A
// disable can leave at the suspension without running the backedge.
// CHECK: %[[CELL:.*]] = simulation.ref.alloc
// CHECK: cf.br ^[[LOOP:bb[0-9]+]](%[[CELL]] :
// CHECK: ^[[LOOP]](%[[SLOT:[^:]+]]:
// CHECK: %[[INDEX:.*]] = simulation.ref.load %{{.*}} : !simulation.ref<i32> -> i32
// CHECK: %[[COL:.*]] = simulation.ref.load %{{.*}} : !simulation.ref<!simulation.packed_array<99 : 0 x !simulation.logic<1>>>
// CHECK: simulation.array.extract_dynamic
// CHECK: simulation.ref.store %[[COL]] to %[[SLOT]]
// CHECK: simulation.observer.bind @[[OBS:[^( ]+]] values({{.*}}, %[[SAMPLE:[^,]+]], %[[INDEX]], %[[SLOT]], %[[SAMPLE]] :
// CHECK-SAME: captures 5
// CHECK: simulation.suspend.observe {{.*}}, %[[SLOT]] conditions 0 edges [1] indices [-1] to ^[[RESUME:bb[0-9]+]]
// CHECK: ^[[RESUME]](%[[LIVE:[^:]+]]:
// CHECK: cf.br ^[[LOOP]](%[[LIVE]] :
// CHECK: simulation.func private @[[OBS]](
// CHECK-NOT: simulation.ref.load
// CHECK: simulation.ref.load %{{.*}} : !simulation.ref<!simulation.packed_array<99 : 0 x !simulation.logic<1>>>
// CHECK-NOT: simulation.ref.load
// CHECK: simulation.array.extract_dynamic

!bit = !talos.integral<1, false, false, 0 : 0, bit>
!vec = !talos.ranged_packed_array<3 : 0 x !bit>
!matrix = !talos.ranged_packed_array<1 : 0 x !vec>
!wide = !talos.ranged_packed_array<99 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>
!int = !talos.integral<32, true, false, 31 : 0, int>
module {
  talos.sv.symbol.definition @def <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 2 : i64, referenced_path = "top", referenced_symbol = @def}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> attributes {time_precision_fs = 1 : i64, time_unit_fs = 1 : i64} {
        talos.sv.symbol.variable @clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 4 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 5 : i64, semantic_type = !matrix}> {}
        talos.sv.symbol.variable @idx <{hierarchical_name = "top.idx", lifetime = 1 : i32, name = "idx", node_id = 6 : i64, semantic_type = !int}> {}
        talos.sv.symbol.variable @col <{hierarchical_name = "top.col", lifetime = 1 : i32, name = "col", node_id = 16 : i64, semantic_type = !wide}> {}
        talos.sv.symbol.clocking_block @cb <{hierarchical_name = "top.cb", is_default = false, is_global = false, name = "cb", node_id = 7 : i64}> {
          talos.sv.symbol.clock_var @sample <{direction = 0 : i32, has_input_delay = false, has_output_delay = false, hierarchical_name = "top.cb.v", input_edge = 0 : i32, lifetime = 1 : i32, name = "v", node_id = 8 : i64, output_edge = 0 : i32, semantic_type = !matrix}> {}
        }
        talos.sv.symbol.procedural_block @waiter <{hierarchical_name = "top", node_id = 9 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1 : i64, time_unit_fs = 1 : i64} {
          talos.sv.statement.forever_loop <{node_id = 19 : i64}> {
            talos.sv.statement.timed <{node_id = 10 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 11 : i64}> {
                talos.sv.expression.element_select <{node_id = 12 : i64, semantic_type = !bit}> {
                  talos.sv.expression.element_select <{node_id = 17 : i64, semantic_type = !vec}> {
                    talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.cb.v", referenced_symbol = @root::@top::@body::@cb::@sample, semantic_type = !matrix}> attributes {
                      clocking_variable, clocking_access_direction = 0 : i32,
                      clocking_event_edge = 1 : i32, clocking_event_path = "top.clk",
                      clocking_event_symbol = @root::@top::@body::@clk,
                      clocking_input_skew_edge = 0 : i32, clocking_input_skew_one_step,
                      clocking_source_path = "top.v", clocking_source_symbol = @root::@top::@body::@v,
                      clocking_time_precision_fs = 1 : i64, clocking_time_unit_fs = 1 : i64
                    } {}
                    talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.idx", referenced_symbol = @root::@top::@body::@idx, semantic_type = !int}> {}
                  }
                  talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.col", referenced_symbol = @root::@top::@body::@col, semantic_type = !wide}> {}
                }
              }
              talos.sv.statement.empty <{node_id = 15 : i64}> {}
            }
          }
        }
      }
    }
  }
}
