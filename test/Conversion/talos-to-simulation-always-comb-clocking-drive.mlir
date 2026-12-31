// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// interface I; ... clocking cb @(posedge clk); output g; endclocking
//   function void f(); cb.g <= 1; endfunction endinterface
// always_comb begin y = i.g; v.cb.g <= 1; end
// always_comb begin z = i.g; v.f(); end
//
// A drive of a clocking block writes its signal at the clocking event and not in
// the block (IEEE 1800-2023 14.16). So the blocks wait for i.g like for any
// other variable (9.2.2.2.1).

// CHECK: simulation.suspend.change {{[^{]*}}<{site = #schedule.continuation<id = {{[0-9]+}}>}> : !simulation.ref<i1>
// CHECK: simulation.suspend.any {{.*}}<{site = #schedule.continuation<id = {{[0-9]+}}>}> : !simulation.ref<i1>,

!bit = !talos.integral<1, false, false, 0 : 0, bit>
!int = !talos.integral<32, true, false, 31 : 0, int>
module {
  talos.sv.symbol.root @r <{node_id = 2 : i64}> {
    talos.sv.symbol.instance @top <{node_id = 4 : i64}> {
      talos.sv.symbol.instance_body @top2 <{name = "top", node_id = 5 : i64}> {
        talos.sv.symbol.variable @y <{hierarchical_name = "top.y", lifetime = 1 : i32, node_id = 6 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @z <{hierarchical_name = "top.z", lifetime = 1 : i32, node_id = 7 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.instance @i <{node_id = 8 : i64}> {
          talos.sv.symbol.instance_body @I <{hierarchical_name = "top.i", name = "I", node_id = 9 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, virtual_interface_identity = @r::@top2::@i} {
            talos.sv.symbol.variable @clk <{hierarchical_name = "top.i.clk", lifetime = 1 : i32, node_id = 10 : i64, semantic_type = !bit}> {}
            talos.sv.symbol.variable @g <{hierarchical_name = "top.i.g", lifetime = 1 : i32, node_id = 11 : i64, semantic_type = !bit}> {}
            talos.sv.symbol.clocking_block @cb <{is_default = false, is_global = false, node_id = 12 : i64}> {
              talos.sv.symbol.clock_var @g2 <{direction = 1 : i32, has_input_delay = false, has_output_delay = false, input_edge = 0 : i32, node_id = 15 : i64, output_edge = 0 : i32}> {}
            }
            talos.sv.symbol.subroutine @f <{name = "f", node_id = 17 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> {
              talos.sv.expression.assignment <{assignment_kind = 1 : i32, node_id = 19 : i64, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.i.cb.g", referenced_symbol = @r::@top::@top2::@i::@I::@cb::@g2, semantic_type = !bit}> attributes {clocking_access_direction = 1 : i32, clocking_event_edge = 1 : i32, clocking_event_path = "top.i.clk", clocking_source_path = "top.i.g", clocking_variable} {}
                talos.sv.expression.integer_literal <{constant_value = "1", node_id = 22 : i64, semantic_type = !int}> {}
              }
            }
          }
        }
        talos.sv.symbol.variable @v <{hierarchical_name = "top.v", lifetime = 1 : i32, node_id = 23 : i64, semantic_type = !talos.virtual_interface<@r::@top2::@i, "">}> {}
        talos.sv.symbol.procedural_block @p <{hierarchical_name = "top", node_id = 24 : i64, procedure_kind = 3 : i32}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 28 : i64, semantic_type = !bit}> {
            talos.sv.expression.named_value <{node_id = 29 : i64, referenced_path = "top.y", referenced_symbol = @r::@top::@top2::@y, semantic_type = !bit}> {}
            talos.sv.expression.hierarchical_value <{node_id = 30 : i64, referenced_path = "top.i.g", referenced_symbol = @r::@top::@top2::@i::@I::@g, semantic_type = !bit}> {}
          }
          talos.sv.expression.assignment <{assignment_kind = 1 : i32, node_id = 32 : i64, semantic_type = !bit}> {
            talos.sv.expression.member_access <{node_id = 33 : i64, referenced_path = "top.I.cb.g", referenced_symbol = @r::@top::@top2::@I2::@cb2::@g3, semantic_type = !bit}> attributes {member_name = "g", virtual_interface_clock_event_edge = 1 : i32, virtual_interface_clock_member = "clk", virtual_interface_clocking} {
              talos.sv.expression.named_value <{node_id = 34 : i64, referenced_path = "top.v", referenced_symbol = @r::@top::@top2::@v, semantic_type = !talos.virtual_interface<@r::@top2::@i, "">}> {}
            }
            talos.sv.expression.integer_literal <{constant_value = "1", node_id = 36 : i64, semantic_type = !int}> {}
          }
        }
        talos.sv.symbol.procedural_block @p2 <{hierarchical_name = "top", node_id = 37 : i64, procedure_kind = 3 : i32}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 41 : i64, semantic_type = !bit}> {
            talos.sv.expression.named_value <{node_id = 42 : i64, referenced_path = "top.z", referenced_symbol = @r::@top::@top2::@z, semantic_type = !bit}> {}
            talos.sv.expression.hierarchical_value <{node_id = 43 : i64, referenced_path = "top.i.g", referenced_symbol = @r::@top::@top2::@i::@I::@g, semantic_type = !bit}> {}
          }
          talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "f", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = true, is_super_class = false, is_system_call = false, node_id = 45 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
            talos.sv.expression.named_value <{node_id = 46 : i64, referenced_path = "top.v", referenced_symbol = @r::@top::@top2::@v, semantic_type = !talos.virtual_interface<@r::@top2::@i, "">}> {}
          }
        }
        talos.sv.symbol.instance_body @I2 <{node_id = 47 : i64}> attributes {is_virtual_interface_type_instance = true} {
          talos.sv.symbol.clocking_block @cb2 <{is_default = false, is_global = false, node_id = 50 : i64}> {
            talos.sv.symbol.clock_var @g3 <{direction = 1 : i32, has_input_delay = false, has_output_delay = false, input_edge = 0 : i32, node_id = 53 : i64, output_edge = 0 : i32}> {}
          }
          talos.sv.symbol.subroutine @f2 <{node_id = 55 : i64, subroutine_kind = 0 : i32}> {}
        }
      }
    }
  }
}
