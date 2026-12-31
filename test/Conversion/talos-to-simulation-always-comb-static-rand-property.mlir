// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// class C; static rand bit g; endclass
// always_comb begin y = C::g; void'(c.randomize()); end
//
// randomize() writes the static property g if the object has g enabled (IEEE
// 1800-2023 18.4, 18.8). So the block waits for g, but its own write does not
// start it again (9.2.2.2.1).

// CHECK: simulation.suspend.change {{.*}} {schedule.procedural_event_wait} :

!bit = !talos.integral<1, false, false, 0 : 0, bit>
!int = !talos.integral<32, true, false, 31 : 0, int>
!C = !talos.class_handle<@r::@top::@C>
module {
  talos.sv.symbol.root @r <{node_id = 1 : i64}> {
    talos.sv.symbol.instance @t <{node_id = 2 : i64}> {
      talos.sv.symbol.instance_body @top <{name = "top", node_id = 3 : i64}> {
        talos.sv.symbol.variable @y <{hierarchical_name = "top.y", lifetime = 1 : i32, node_id = 4 : i64, semantic_type = !bit}> {}
        talos.sv.type.class_type @C <{bitstream_width = 1 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "C", node_id = 5 : i64, semantic_type = !C}> {
          talos.sv.symbol.class_property @g <{hierarchical_name = "top.C::g", lifetime = 1 : i32, name = "g", node_id = 6 : i64, rand_mode = 1 : i32, semantic_type = !bit}> {}
        }
        talos.sv.symbol.variable @c <{hierarchical_name = "top.c", lifetime = 1 : i32, node_id = 7 : i64, semantic_type = !C}> {}
        talos.sv.symbol.procedural_block @p <{hierarchical_name = "top", node_id = 8 : i64, procedure_kind = 3 : i32}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 9 : i64, semantic_type = !bit}> {
            talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "top.y", referenced_symbol = @r::@t::@top::@y, semantic_type = !bit}> {}
            talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.C::g", referenced_symbol = @r::@t::@top::@C::@g, semantic_type = !bit}> {}
          }
          talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 12 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> {
            talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.c", referenced_symbol = @r::@t::@top::@c, semantic_type = !C}> {}
          }
        }
      }
    }
  }
}
