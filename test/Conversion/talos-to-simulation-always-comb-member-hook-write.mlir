// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// class I; function void post_randomize(); g = 1; endfunction endclass
// class O; rand I i; endclass
// always_comb begin y = g; void'(o.randomize()); end
//
// randomize() also calls the hooks of the member i if it has an object (IEEE
// 1800-2023 18.6.2). So the block waits for g, but its own write does not start
// it again (9.2.2.2.1).

// CHECK: simulation.suspend.change {{.*}} {schedule.procedural_event_wait} :

!bit = !talos.integral<1, false, false, 0 : 0, bit>
!int = !talos.integral<32, true, false, 31 : 0, int>
!I = !talos.class_handle<@r::@top::@I>
!O = !talos.class_handle<@r::@top::@O>
module {
  talos.sv.symbol.root @r <{node_id = 1 : i64}> {
    talos.sv.symbol.instance @t <{node_id = 2 : i64}> {
      talos.sv.symbol.instance_body @top <{name = "top", node_id = 3 : i64}> {
        talos.sv.symbol.variable @g <{hierarchical_name = "top.g", lifetime = 1 : i32, node_id = 4 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @y <{hierarchical_name = "top.y", lifetime = 1 : i32, node_id = 5 : i64, semantic_type = !bit}> {}
        talos.sv.type.class_type @I <{bitstream_width = 0 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "I", node_id = 6 : i64, semantic_type = !I}> {
          talos.sv.symbol.subroutine @post_randomize <{is_pre_post_randomize, name = "post_randomize", node_id = 7 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32, this_variable_path = "top.I::post_randomize.this"}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 8 : i64, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 9 : i64, referenced_path = "top.g", referenced_symbol = @r::@t::@top::@g, semantic_type = !bit}> {}
              talos.sv.expression.integer_literal <{constant_value = "1", node_id = 10 : i64, semantic_type = !int}> {}
            }
          }
        }
        talos.sv.type.class_type @O <{bitstream_width = 0 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "O", node_id = 11 : i64, semantic_type = !O}> {
          talos.sv.symbol.class_property @i <{name = "i", node_id = 12 : i64, rand_mode = 1 : i32, semantic_type = !I}> {}
        }
        talos.sv.symbol.variable @o <{hierarchical_name = "top.o", lifetime = 1 : i32, node_id = 13 : i64, semantic_type = !O}> {}
        talos.sv.symbol.procedural_block @p <{hierarchical_name = "top", node_id = 14 : i64, procedure_kind = 3 : i32}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 15 : i64, semantic_type = !bit}> {
            talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.y", referenced_symbol = @r::@t::@top::@y, semantic_type = !bit}> {}
            talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "top.g", referenced_symbol = @r::@t::@top::@g, semantic_type = !bit}> {}
          }
          talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 18 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> {
            talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "top.o", referenced_symbol = @r::@t::@top::@o, semantic_type = !O}> {}
          }
        }
      }
    }
  }
}
