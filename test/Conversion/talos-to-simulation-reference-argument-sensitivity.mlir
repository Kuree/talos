// RUN: talos-opt %s --pass-pipeline='builtin.module(talos-sim-prepare-unit-lowering,simulation.design(simulation.func(talos-sim-lower-unit)))' | FileCheck %s

// A ref formal names its actual (IEEE 1800-2023 13.5.2), so an implicit event
// list covers an element passed to it (9.2.2.2.1, 9.4.2.2). What the subroutine
// writes there must not wake the process that called it.

!bit = !talos.integral<1, false, false, 0 : 0, bit>
!nibble = !talos.ranged_packed_array<3 : 0 x !bit>
!array = !talos.ranged_unpacked_array<0 : 1 x !nibble>
!index = !talos.integral<32, true, false, 31 : 0, int>
!value = !simulation.packed_array<3 : 0 x i1>
!value_ref = !simulation.ref<!value>
!array_ref = !simulation.ref<!simulation.unpacked_array<0 : 1 x !value>>
!formal = !simulation.argument_ref<!value>
#ref = #simulation.callee_formal<direction = ref, type = !value, isSigned = false, argumentRef = false, isStatic = false>
#m = #simulation.argument_binding<path = "top.m", argument = 1, kind = direct, copyOut = false>

module {
  simulation.design @reference_argument_sensitivity {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !simulation.unpacked_array<0 : 1 x !value> design hierarchy "top.m"
    simulation.code_unit.decl 1 in 0 function hierarchy "top.get"
    simulation.code_unit.decl 2 in 0 function hierarchy "top.copy"
    simulation.code_unit.decl 3 in 0 task hierarchy "top.show"
    simulation.code_unit.decl 4 in 0 always_comb hierarchy "top.read"
    simulation.code_unit.decl 5 in 0 always_comb hierarchy "top.copy_element"
    simulation.code_unit.decl 90 in 0 always_comb hierarchy "top.own_element"
    simulation.code_unit.decl 6 in 0 always_comb hierarchy "top.enable"
    simulation.code_unit.decl 7 in 0 always hierarchy "top.star"

    simulation.func private @get(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !formal {simulation.capture_kind = 1 : i32}) -> !value <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> attributes {simulation.lowered} {
      %0 = simulation.argument_ref.load %v : !formal -> !value
      simulation.return %0 : !value
    }
    simulation.func private @copy(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %to: !formal {simulation.capture_kind = 1 : i32}, %from: !formal {simulation.capture_kind = 1 : i32}) <{code_unit_id = 2 : i64, entry_kind = 8 : i32}> attributes {simulation.lowered, simulation.void_function} {
      %0 = simulation.argument_ref.load %from : !formal -> !value
      simulation.argument_ref.store %0 to %to : !value, !formal
      simulation.return
    }
    simulation.func private @show(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !value_ref {simulation.capture_kind = 1 : i32}) <{code_unit_id = 3 : i64, entry_kind = 12 : i32}> attributes {simulation.lowered} {
      simulation.return
    }

    // m[1] = get(m[0])
    // CHECK-LABEL: simulation.func @read(
    // CHECK: simulation.ref.store %{{.*}} to
    // CHECK-NEXT: %[[READ:.*]] = simulation.ref.subelement %arg1{{\[}}[0]]
    // CHECK-NEXT: simulation.suspend.change %[[READ]] to ^{{bb[0-9]+}} :
    simulation.func @read(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %m: !array_ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{code_unit_id = 4 : i64, entry_kind = 4 : i32}> attributes {simulation.bindings = [#m]} {
      talos.sv.statement.expression_statement <{node_id = 9 : i64}> {
        talos.sv.expression.assignment <{node_id = 1 : i64, assignment_kind = 0 : i32, semantic_type = !nibble}> attributes {is_signed = false} {
          talos.sv.expression.element_select <{node_id = 2 : i64, semantic_type = !nibble}> {
            talos.sv.expression.named_value <{node_id = 3 : i64, referenced_path = "top.m", referenced_symbol = @m, semantic_type = !array}> {}
            talos.sv.expression.integer_literal <{node_id = 4 : i64, constant_value = "1", semantic_type = !index}> attributes {is_signed = true} {}
          }
          talos.sv.expression.call <{node_id = 5 : i64, argument_count = 1 : i64, callee_name = "get", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, referenced_path = "top.get", referenced_symbol = @get, semantic_type = !nibble, subroutine_kind = 0 : i32}> attributes {simulation.callee = @get, simulation.callee_captures = [], simulation.callee_formals = [#ref]} {
            talos.sv.expression.element_select <{node_id = 6 : i64, semantic_type = !nibble}> {
              talos.sv.expression.named_value <{node_id = 7 : i64, referenced_path = "top.m", referenced_symbol = @m, semantic_type = !array}> {}
              talos.sv.expression.integer_literal <{node_id = 8 : i64, constant_value = "0", semantic_type = !index}> attributes {is_signed = true} {}
            }
          }
        }
      }
      simulation.return
    }

    // copy(m[1], m[0]), where copy may write either element.
    // CHECK-LABEL: simulation.func @copy_element(
    // CHECK: simulation.call @copy(
    // CHECK: simulation.suspend.change %arg1 to {{.*}}schedule.procedural_event_wait
    simulation.func @copy_element(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %m: !array_ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{code_unit_id = 5 : i64, entry_kind = 4 : i32}> attributes {simulation.bindings = [#m], simulation.passes_writable_reference} {
      talos.sv.statement.expression_statement <{node_id = 17 : i64}> {
        talos.sv.expression.call <{node_id = 10 : i64, argument_count = 2 : i64, callee_name = "copy", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, referenced_path = "top.copy", referenced_symbol = @copy, semantic_type = !talos.void, subroutine_kind = 0 : i32}> attributes {simulation.callee = @copy, simulation.callee_captures = [], simulation.callee_formals = [#ref, #ref]} {
          talos.sv.expression.element_select <{node_id = 11 : i64, semantic_type = !nibble}> {
            talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.m", referenced_symbol = @m, semantic_type = !array}> {}
            talos.sv.expression.integer_literal <{node_id = 13 : i64, constant_value = "1", semantic_type = !index}> attributes {is_signed = true} {}
          }
          talos.sv.expression.element_select <{node_id = 14 : i64, semantic_type = !nibble}> {
            talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.m", referenced_symbol = @m, semantic_type = !array}> {}
            talos.sv.expression.integer_literal <{node_id = 16 : i64, constant_value = "0", semantic_type = !index}> attributes {is_signed = true} {}
          }
        }
      }
      simulation.return
    }

    // copy(m[1], m[1]): another process may pass m[0] the same way, and what
    // it writes there must not wake this one.
    // CHECK-LABEL: simulation.func @own_element(
    // CHECK: simulation.call @copy(
    // CHECK: %[[OWN:.*]] = simulation.ref.subelement %arg1{{\[}}[1]]
    // CHECK-NEXT: simulation.suspend.change %[[OWN]] to {{.*}}schedule.procedural_event_wait
    simulation.func @own_element(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %m: !array_ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{code_unit_id = 90 : i64, entry_kind = 4 : i32}> attributes {simulation.bindings = [#m], simulation.passes_writable_reference} {
      talos.sv.statement.expression_statement <{node_id = 917 : i64}> {
        talos.sv.expression.call <{node_id = 910 : i64, argument_count = 2 : i64, callee_name = "copy", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, referenced_path = "top.copy", referenced_symbol = @copy, semantic_type = !talos.void, subroutine_kind = 0 : i32}> attributes {simulation.callee = @copy, simulation.callee_captures = [], simulation.callee_formals = [#ref, #ref]} {
          talos.sv.expression.element_select <{node_id = 911 : i64, semantic_type = !nibble}> {
            talos.sv.expression.named_value <{node_id = 912 : i64, referenced_path = "top.m", referenced_symbol = @m, semantic_type = !array}> {}
            talos.sv.expression.integer_literal <{node_id = 913 : i64, constant_value = "1", semantic_type = !index}> attributes {is_signed = true} {}
          }
          talos.sv.expression.element_select <{node_id = 914 : i64, semantic_type = !nibble}> {
            talos.sv.expression.named_value <{node_id = 915 : i64, referenced_path = "top.m", referenced_symbol = @m, semantic_type = !array}> {}
            talos.sv.expression.integer_literal <{node_id = 916 : i64, constant_value = "1", semantic_type = !index}> attributes {is_signed = true} {}
          }
        }
      }
      simulation.return
    }

    // show(m[0]): the arguments of a task call count, its contents do not.
    // CHECK-LABEL: simulation.func @enable(
    // CHECK: simulation.task.call @show(
    // CHECK: %[[SHOWN:.*]] = simulation.ref.subelement %arg1{{\[}}[0]]
    // CHECK-NEXT: simulation.suspend.change %[[SHOWN]] to
    simulation.func @enable(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %m: !array_ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{code_unit_id = 6 : i64, entry_kind = 4 : i32}> attributes {simulation.bindings = [#m]} {
      talos.sv.statement.expression_statement <{node_id = 22 : i64}> {
        talos.sv.expression.call <{node_id = 18 : i64, argument_count = 1 : i64, callee_name = "show", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, referenced_path = "top.show", referenced_symbol = @show, semantic_type = !talos.void, subroutine_kind = 1 : i32}> attributes {simulation.callee = @show, simulation.callee_captures = [], simulation.callee_formals = [#ref], simulation.is_task} {
          talos.sv.expression.element_select <{node_id = 19 : i64, semantic_type = !nibble}> {
            talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.m", referenced_symbol = @m, semantic_type = !array}> {}
            talos.sv.expression.integer_literal <{node_id = 21 : i64, constant_value = "0", semantic_type = !index}> attributes {is_signed = true} {}
          }
        }
      }
      simulation.return
    }

    // always @* m[1] = get(m[0]): the wait precedes the call, and with it the
    // view made to pass m[0].
    // CHECK-LABEL: simulation.func @star(
    // CHECK: simulation.suspend.change %arg1 to
    // CHECK: simulation.call @get(
    simulation.func @star(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %m: !array_ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{code_unit_id = 7 : i64, entry_kind = 3 : i32}> attributes {simulation.bindings = [#m]} {
      talos.sv.statement.timed <{node_id = 32 : i64}> {
        talos.sv.timing.implicit_event <{node_id = 33 : i64}> attributes {
          simulation.inferred_wait = [#simulation.wait_name<root = "top.m",
              part = <parts = [0, 9223372036854775807]>, use = "value",
              source = loc(unknown)>]} {}
        talos.sv.statement.expression_statement <{node_id = 23 : i64}> {
          talos.sv.expression.assignment <{node_id = 24 : i64, assignment_kind = 0 : i32, semantic_type = !nibble}> attributes {is_signed = false} {
            talos.sv.expression.element_select <{node_id = 25 : i64, semantic_type = !nibble}> {
              talos.sv.expression.named_value <{node_id = 26 : i64, referenced_path = "top.m", referenced_symbol = @m, semantic_type = !array}> {}
              talos.sv.expression.integer_literal <{node_id = 27 : i64, constant_value = "1", semantic_type = !index}> attributes {is_signed = true} {}
            }
            talos.sv.expression.call <{node_id = 28 : i64, argument_count = 1 : i64, callee_name = "get", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, referenced_path = "top.get", referenced_symbol = @get, semantic_type = !nibble, subroutine_kind = 0 : i32}> attributes {simulation.callee = @get, simulation.callee_captures = [], simulation.callee_formals = [#ref]} {
              talos.sv.expression.element_select <{node_id = 29 : i64, semantic_type = !nibble}> {
                talos.sv.expression.named_value <{node_id = 30 : i64, referenced_path = "top.m", referenced_symbol = @m, semantic_type = !array}> {}
                talos.sv.expression.integer_literal <{node_id = 31 : i64, constant_value = "0", semantic_type = !index}> attributes {is_signed = true} {}
              }
            }
          }
        }
      }
      simulation.return
    }
  }
}
