// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// always_comb begin x = i.g; v.g = 1; end
// always_comb begin y = i.g; v.g <= 1; end
// always_comb begin z = i.g; v.f(); end   // f writes g
//
// The virtual interface v can select i (IEEE 1800-2023 25.9). So each block waits
// for i.g, but its own write does not start it again (9.2.2.2.1).

// CHECK: simulation.suspend.change {{.*}} {schedule.procedural_event_wait} :
// CHECK: simulation.suspend.change {{.*}} {schedule.own_updates_ignored_wait, schedule.procedural_event_wait} :
// CHECK: simulation.suspend.any {{.*}} {schedule.procedural_event_wait} :

!bit = !talos.integral<1, false, false, 0 : 0, bit>
!int = !talos.integral<32, true, false, 31 : 0, int>
!vif = !talos.virtual_interface<@r::@top::@i2, "">
module {
  talos.sv.symbol.root @r <{node_id = 1 : i64}> {
    talos.sv.symbol.instance @t <{node_id = 2 : i64}> {
      talos.sv.symbol.instance_body @top <{name = "top", node_id = 3 : i64}> {
        talos.sv.symbol.variable @x <{hierarchical_name = "top.x", lifetime = 1 : i32, node_id = 4 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @y <{hierarchical_name = "top.y", lifetime = 1 : i32, node_id = 5 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @z <{hierarchical_name = "top.z", lifetime = 1 : i32, node_id = 6 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.instance @i2 <{node_id = 7 : i64}> {
          talos.sv.symbol.instance_body @I <{hierarchical_name = "top.i", name = "I", node_id = 8 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, virtual_interface_identity = @r::@top::@i2} {
            talos.sv.symbol.variable @g <{hierarchical_name = "top.i.g", lifetime = 1 : i32, node_id = 9 : i64, semantic_type = !bit}> {}
            talos.sv.symbol.subroutine @f <{name = "f", node_id = 10 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 11 : i64, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.i.g", referenced_symbol = @r::@t::@top::@i2::@I::@g, semantic_type = !bit}> {}
                talos.sv.expression.integer_literal <{constant_value = "1", node_id = 13 : i64, semantic_type = !int}> {}
              }
            }
          }
        }
        talos.sv.symbol.variable @v <{hierarchical_name = "top.v", lifetime = 1 : i32, node_id = 14 : i64, semantic_type = !vif}> {}
        talos.sv.symbol.procedural_block @p <{hierarchical_name = "top", node_id = 15 : i64, procedure_kind = 3 : i32}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 16 : i64, semantic_type = !bit}> {
            talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "top.x", referenced_symbol = @r::@t::@top::@x, semantic_type = !bit}> {}
            talos.sv.expression.hierarchical_value <{node_id = 18 : i64, referenced_path = "top.i.g", referenced_symbol = @r::@t::@top::@i2::@I::@g, semantic_type = !bit}> {}
          }
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 19 : i64, semantic_type = !bit}> {
            talos.sv.expression.member_access <{node_id = 20 : i64, referenced_path = "top.I.g", referenced_symbol = @r::@t::@top::@I2::@g2, semantic_type = !bit}> attributes {member_name = "g"} {
              talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "top.v", referenced_symbol = @r::@t::@top::@v, semantic_type = !vif}> {}
            }
            talos.sv.expression.integer_literal <{constant_value = "1", node_id = 22 : i64, semantic_type = !int}> {}
          }
        }
        talos.sv.symbol.procedural_block @p2 <{hierarchical_name = "top", node_id = 23 : i64, procedure_kind = 3 : i32}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 24 : i64, semantic_type = !bit}> {
            talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "top.y", referenced_symbol = @r::@t::@top::@y, semantic_type = !bit}> {}
            talos.sv.expression.hierarchical_value <{node_id = 26 : i64, referenced_path = "top.i.g", referenced_symbol = @r::@t::@top::@i2::@I::@g, semantic_type = !bit}> {}
          }
          talos.sv.expression.assignment <{assignment_kind = 1 : i32, node_id = 27 : i64, semantic_type = !bit}> {
            talos.sv.expression.member_access <{node_id = 28 : i64, referenced_path = "top.I.g", referenced_symbol = @r::@t::@top::@I2::@g2, semantic_type = !bit}> attributes {member_name = "g"} {
              talos.sv.expression.named_value <{node_id = 29 : i64, referenced_path = "top.v", referenced_symbol = @r::@t::@top::@v, semantic_type = !vif}> {}
            }
            talos.sv.expression.integer_literal <{constant_value = "1", node_id = 30 : i64, semantic_type = !int}> {}
          }
        }
        talos.sv.symbol.procedural_block @p3 <{hierarchical_name = "top", node_id = 31 : i64, procedure_kind = 3 : i32}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 32 : i64, semantic_type = !bit}> {
            talos.sv.expression.named_value <{node_id = 33 : i64, referenced_path = "top.z", referenced_symbol = @r::@t::@top::@z, semantic_type = !bit}> {}
            talos.sv.expression.hierarchical_value <{node_id = 34 : i64, referenced_path = "top.i.g", referenced_symbol = @r::@t::@top::@i2::@I::@g, semantic_type = !bit}> {}
          }
          talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "f", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = true, is_super_class = false, is_system_call = false, node_id = 35 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
            talos.sv.expression.named_value <{node_id = 36 : i64, referenced_path = "top.v", referenced_symbol = @r::@t::@top::@v, semantic_type = !vif}> {}
          }
        }
        talos.sv.symbol.instance_body @I2 <{node_id = 37 : i64}> attributes {is_virtual_interface_type_instance = true} {
          talos.sv.symbol.variable @g2 <{node_id = 38 : i64}> {}
        }
      }
    }
  }
}
