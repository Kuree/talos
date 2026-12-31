// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// class C; int f; task t(ref int x); @* f = x; endtask endclass
// module top; C p; int i; initial p.t(i); endmodule
// IEEE 1800-2023 9.4.2.2, 13.5.2: @* waits for a change of the variable that a
// ref argument names, whichever that is. The wait compares its value, since the
// actual may be an element of a queue that reports a change of any other one.

// CHECK-LABEL: simulation.func private @unit_0.$changed_argument(
// CHECK-SAME: %[[ACTUAL:[a-z0-9]+]]: !simulation.argument_ref<i32>
// CHECK: %[[NOW:.+]] = simulation.argument_ref.load %[[ACTUAL]]
// CHECK: simulation.return %[[NOW]] : i32
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: %[[X:[a-z0-9]+]]: !simulation.argument_ref<i32>
// CHECK: %[[OLD:.+]] = simulation.argument_ref.load %[[X]]
// CHECK: %[[WAIT:.+]] = simulation.observer.bind @unit_0.$changed_argument values(%[[X]], %[[X]] {{.*}} captures 1
// CHECK: simulation.suspend.observe %{{.+}}, %[[WAIT]], %{{.+}}, %[[OLD]] conditions 0

!int = !talos.integral<32, true, false, 31 : 0, int>
!c = !talos.class_handle<@s1.$root::@s2::@s3.C>
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
      talos.sv.type.class_type @s3.C <{bitstream_width = 32 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "C", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "C", node_id = 3 : i64, semantic_type = !c, this_variable_path = "C::this", this_variable_symbol = @s1.$root::@s2::@s3.C::@s25.this}> {
        talos.sv.symbol.class_property @s4.f <{hierarchical_name = "C::f", name = "f", node_id = 4 : i64, semantic_type = !int}> {}
        talos.sv.symbol.subroutine @s5.t <{hierarchical_name = "C::t", name = "t", node_id = 5 : i64, semantic_type = !talos.subroutine<(!int) -> (), true>, subroutine_kind = 1 : i32, this_variable_path = "C::t.this", this_variable_symbol = @s1.$root::@s2::@s3.C::@s5.t::@s7.this}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 6 : i64}> {
            talos.sv.timing.implicit_event <{node_id = 7 : i64}> {}
            talos.sv.statement.expression_statement <{node_id = 8 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 9 : i64, semantic_type = !int}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "C::f", referenced_symbol = @s1.$root::@s2::@s3.C::@s4.f, semantic_type = !int}> attributes {is_signed = true} {}
                talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "C::t.x", referenced_symbol = @s1.$root::@s2::@s3.C::@s5.t::@s6.x, semantic_type = !int}> attributes {is_signed = true} {}
              }
            }
          }
          talos.sv.symbol.formal_argument @s6.x <{direction = 3 : i32, hierarchical_name = "C::t.x", name = "x", node_id = 12 : i64, semantic_type = !int}> {}
          talos.sv.symbol.variable @s7.this <{hierarchical_name = "C::t.this", is_compiler_generated, is_const, name = "this", node_id = 13 : i64, semantic_type = !c}> {}
        }
        talos.sv.symbol.variable @s25.this <{hierarchical_name = "C::this", is_compiler_generated, is_const, name = "this", node_id = 43 : i64, semantic_type = !c}> {}
      }
    }
    talos.sv.symbol.instance @s20.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 34 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s21.top <{hierarchical_name = "top", name = "top", node_id = 35 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s22.p <{hierarchical_name = "top.p", lifetime = 1 : i32, name = "p", node_id = 36 : i64, semantic_type = !c}> {}
        talos.sv.symbol.variable @s23.i <{hierarchical_name = "top.i", lifetime = 1 : i32, name = "i", node_id = 37 : i64, semantic_type = !int}> {}
        talos.sv.symbol.procedural_block @s24 <{hierarchical_name = "top", node_id = 38 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 39 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "t", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = true, is_super_class = false, is_system_call = false, node_id = 40 : i64, referenced_path = "C::t", referenced_symbol = @s1.$root::@s2::@s3.C::@s5.t, semantic_type = !talos.void, subroutine_kind = 1 : i32}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 41 : i64, referenced_path = "top.p", referenced_symbol = @s1.$root::@s20.top::@s21.top::@s22.p, semantic_type = !c}> attributes {is_signed = false} {}
              talos.sv.expression.named_value <{node_id = 42 : i64, referenced_path = "top.i", referenced_symbol = @s1.$root::@s20.top::@s21.top::@s23.i, semantic_type = !int}> attributes {is_signed = true} {}
            }
          }
        }
      }
    }
  }
}
