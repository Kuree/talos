// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// export "DPI-C" function f;
// function void f(); g <= 1; endfunction
// import "DPI-C" context function void c();
// always_comb begin y = g; c(); end
//
// c() can call f() (IEEE 1800-2023 35.5.3), and can also write with VPI. The
// updates of the block itself do not start it again (9.2.2.2.1).

// CHECK: simulation.suspend.change {{.*}} {schedule.own_updates_ignored_wait, schedule.procedural_event_wait} :

!bit = !talos.integral<1, false, false, 0 : 0, bit>
!int = !talos.integral<32, true, false, 31 : 0, int>
module {
  talos.sv.symbol.root @r <{node_id = 1 : i64}> {
    talos.sv.symbol.instance @t <{node_id = 2 : i64}> {
      talos.sv.symbol.instance_body @top <{name = "top", node_id = 3 : i64}> {
        talos.sv.symbol.variable @g <{hierarchical_name = "top.g", lifetime = 1 : i32, node_id = 4 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @y <{hierarchical_name = "top.y", lifetime = 1 : i32, node_id = 5 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.subroutine @f <{dpi_export_c_identifier = "f", name = "f", node_id = 6 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> {
          talos.sv.expression.assignment <{assignment_kind = 1 : i32, node_id = 7 : i64, semantic_type = !bit}> {
            talos.sv.expression.named_value <{node_id = 8 : i64, referenced_path = "top.g", referenced_symbol = @r::@t::@top::@g, semantic_type = !bit}> {}
            talos.sv.expression.integer_literal <{constant_value = "1", node_id = 9 : i64, semantic_type = !int}> {}
          }
        }
        talos.sv.symbol.subroutine @c <{dpi_c_identifier = "c", is_dpi_context, is_dpi_import, name = "c", node_id = 10 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> {}
        talos.sv.symbol.procedural_block @p <{hierarchical_name = "top", node_id = 11 : i64, procedure_kind = 3 : i32}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 12 : i64, semantic_type = !bit}> {
            talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.y", referenced_symbol = @r::@t::@top::@y, semantic_type = !bit}> {}
            talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.g", referenced_symbol = @r::@t::@top::@g, semantic_type = !bit}> {}
          }
          talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "c", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 15 : i64, referenced_symbol = @r::@t::@top::@c, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {}
        }
        talos.sv.symbol.procedural_block @p2 <{hierarchical_name = "top", node_id = 16 : i64, procedure_kind = 0 : i32}> {}
      }
    }
  }
}
