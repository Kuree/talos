// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// always_comb begin y = g; t(); b.f(); end   // t updates nothing
// always_comb begin z = g; u(); b.f(); end   // task u: h <= 1
// always_comb begin w = g; w = D::s; v(); b.f(); end   // task v: D::s <= 1
//
// One of the methods that b.f() can call has g <= 1. So each block waits for g
// and ignores its own updates. What a task updates is no update of the block
// (IEEE 1800-2023 9.2.2.2.1): the last block runs again when v changes D::s.

// CHECK-COUNT-2: simulation.suspend.change {{.*}} {schedule.own_updates_ignored_wait, schedule.procedural_event_wait} :
// CHECK: simulation.process.own_updates %false
// CHECK-NEXT: simulation.task.call
// CHECK: simulation.process.own_updates %true
// CHECK: simulation.suspend.any {{.*}} edges [0, 0] {{.*}} {schedule.own_updates_ignored_wait, schedule.procedural_event_wait} :

!bit = !talos.integral<1, false, false, 0 : 0, bit>
!int = !talos.integral<32, true, false, 31 : 0, int>
!B = !talos.class_handle<@r::@top::@B>
!C = !talos.class_handle<@r::@top::@C>
!D = !talos.class_handle<@r::@top::@D>
module {
  talos.sv.symbol.root @r <{node_id = 1 : i64}> {
    talos.sv.symbol.instance @t <{node_id = 2 : i64}> {
      talos.sv.symbol.instance_body @top <{name = "top", node_id = 3 : i64}> {
        talos.sv.symbol.variable @g <{hierarchical_name = "top.g", lifetime = 1 : i32, node_id = 4 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @h <{hierarchical_name = "top.h", lifetime = 1 : i32, node_id = 34 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @y <{hierarchical_name = "top.y", lifetime = 1 : i32, node_id = 5 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @w <{hierarchical_name = "top.w", lifetime = 1 : i32, node_id = 38 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @z <{hierarchical_name = "top.z", lifetime = 1 : i32, node_id = 6 : i64, semantic_type = !bit}> {}
        talos.sv.type.class_type @B <{bitstream_width = 0 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, implemented_interfaces = [], is_abstract = true, is_final = false, is_interface = false, is_uninstantiated = false, name = "B", node_id = 7 : i64, semantic_type = !B}> {
          talos.sv.symbol.method_prototype @f <{extern_implementation_count = 0 : i64, extern_implementation_paths = [], extern_implementation_symbols = [], node_id = 8 : i64, subroutine_kind = 0 : i32}> {
            talos.sv.symbol.subroutine @f2 <{is_pure, is_virtual, name = "f", node_id = 9 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> {}
          }
        }
        talos.sv.type.class_type @C <{base_class = !B, bitstream_width = 0 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "C", node_id = 10 : i64, semantic_type = !C}> {
          talos.sv.symbol.subroutine @f3 <{hierarchical_name = "top.C::f", is_virtual, node_id = 11 : i64, override_symbol = @r::@t::@top::@B::@f::@f2, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32, this_variable_path = "top.C::f.this"}> {
            talos.sv.expression.assignment <{assignment_kind = 1 : i32, node_id = 12 : i64, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.g", referenced_symbol = @r::@t::@top::@g, semantic_type = !bit}> {}
              talos.sv.expression.integer_literal <{constant_value = "1", node_id = 14 : i64, semantic_type = !int}> {}
            }
          }
        }
        talos.sv.type.class_type @D <{base_class = !B, bitstream_width = 0 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "D", node_id = 15 : i64, semantic_type = !D}> {
          talos.sv.symbol.class_property @s <{hierarchical_name = "top.D::s", lifetime = 1 : i32, name = "s", node_id = 39 : i64, semantic_type = !bit}> {}
          talos.sv.symbol.subroutine @f4 <{hierarchical_name = "top.D::f", is_virtual, node_id = 16 : i64, override_symbol = @r::@t::@top::@B::@f::@f2, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32, this_variable_path = "top.D::f.this"}> {}
        }
        talos.sv.symbol.variable @b <{hierarchical_name = "top.b", lifetime = 1 : i32, node_id = 17 : i64, semantic_type = !B}> {}
        talos.sv.symbol.subroutine @t2 <{name = "t", node_id = 18 : i64, subroutine_kind = 1 : i32}> {}
        talos.sv.symbol.subroutine @u <{name = "u", node_id = 19 : i64, subroutine_kind = 1 : i32}> {
          talos.sv.expression.assignment <{assignment_kind = 1 : i32, node_id = 35 : i64, semantic_type = !bit}> {
            talos.sv.expression.named_value <{node_id = 36 : i64, referenced_path = "top.h", referenced_symbol = @r::@t::@top::@h, semantic_type = !bit}> {}
            talos.sv.expression.integer_literal <{constant_value = "1", node_id = 37 : i64, semantic_type = !int}> {}
          }
        }
        talos.sv.symbol.subroutine @v <{name = "v", node_id = 41 : i64, subroutine_kind = 1 : i32}> {
          talos.sv.expression.assignment <{assignment_kind = 1 : i32, node_id = 42 : i64, semantic_type = !bit}> {
            talos.sv.expression.named_value <{node_id = 43 : i64, referenced_path = "top.D::s", referenced_symbol = @r::@t::@top::@D::@s, semantic_type = !bit}> {}
            talos.sv.expression.integer_literal <{constant_value = "1", node_id = 44 : i64, semantic_type = !int}> {}
          }
        }
        talos.sv.symbol.procedural_block @p <{hierarchical_name = "top", node_id = 20 : i64, procedure_kind = 3 : i32}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 21 : i64, semantic_type = !bit}> {
            talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "top.y", referenced_symbol = @r::@t::@top::@y, semantic_type = !bit}> {}
            talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "top.g", referenced_symbol = @r::@t::@top::@g, semantic_type = !bit}> {}
          }
          talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "t", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 24 : i64, referenced_symbol = @r::@t::@top::@t2, semantic_type = !talos.void, subroutine_kind = 1 : i32}> {}
          talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = true, is_super_class = false, is_system_call = false, node_id = 25 : i64, referenced_symbol = @r::@t::@top::@B::@f::@f2, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
            talos.sv.expression.named_value <{node_id = 26 : i64, referenced_path = "top.b", referenced_symbol = @r::@t::@top::@b, semantic_type = !B}> {}
          }
        }
        talos.sv.symbol.procedural_block @p2 <{hierarchical_name = "top", node_id = 27 : i64, procedure_kind = 3 : i32}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 28 : i64, semantic_type = !bit}> {
            talos.sv.expression.named_value <{node_id = 29 : i64, referenced_path = "top.z", referenced_symbol = @r::@t::@top::@z, semantic_type = !bit}> {}
            talos.sv.expression.named_value <{node_id = 30 : i64, referenced_path = "top.g", referenced_symbol = @r::@t::@top::@g, semantic_type = !bit}> {}
          }
          talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "u", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 31 : i64, referenced_symbol = @r::@t::@top::@u, semantic_type = !talos.void, subroutine_kind = 1 : i32}> {}
          talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = true, is_super_class = false, is_system_call = false, node_id = 32 : i64, referenced_symbol = @r::@t::@top::@B::@f::@f2, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
            talos.sv.expression.named_value <{node_id = 33 : i64, referenced_path = "top.b", referenced_symbol = @r::@t::@top::@b, semantic_type = !B}> {}
          }
        }
        talos.sv.symbol.procedural_block @p3 <{hierarchical_name = "top", node_id = 45 : i64, procedure_kind = 3 : i32}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 46 : i64, semantic_type = !bit}> {
            talos.sv.expression.named_value <{node_id = 47 : i64, referenced_path = "top.w", referenced_symbol = @r::@t::@top::@w, semantic_type = !bit}> {}
            talos.sv.expression.named_value <{node_id = 48 : i64, referenced_path = "top.g", referenced_symbol = @r::@t::@top::@g, semantic_type = !bit}> {}
          }
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 52 : i64, semantic_type = !bit}> {
            talos.sv.expression.named_value <{node_id = 53 : i64, referenced_path = "top.w", referenced_symbol = @r::@t::@top::@w, semantic_type = !bit}> {}
            talos.sv.expression.named_value <{node_id = 54 : i64, referenced_path = "top.D::s", referenced_symbol = @r::@t::@top::@D::@s, semantic_type = !bit}> {}
          }
          talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "v", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 49 : i64, referenced_symbol = @r::@t::@top::@v, semantic_type = !talos.void, subroutine_kind = 1 : i32}> {}
          talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = true, is_super_class = false, is_system_call = false, node_id = 50 : i64, referenced_symbol = @r::@t::@top::@B::@f::@f2, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
            talos.sv.expression.named_value <{node_id = 51 : i64, referenced_path = "top.b", referenced_symbol = @r::@t::@top::@b, semantic_type = !B}> {}
          }
        }
      }
    }
  }
}
