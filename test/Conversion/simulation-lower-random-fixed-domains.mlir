// REQUIRES: z3
// RUN: talos-opt %s --pass-pipeline='builtin.module(talos-sim-prepare-unit-lowering,simulation.design(simulation.func(talos-sim-lower-unit),talos-sim-merge-unit-outlines),canonicalize)' 2>&1 | FileCheck %s

// Only the first declared array element has a mode setter. The proof
// for x[0] == 5 checks its retained value against the named values 1
// and 2. The other element is always active (18.3, 18.8).
// CHECK-LABEL: simulation.func private @test
// CHECK: arith.xori %{{.*}}, %c-1_i64
// CHECK-NOT: arith.cmpi eq, %{{.*}}, %c1_i3
// CHECK: %[[HIGH:.*]] = arith.shrui %{{.*}}, %c3_i64 : i64
// CHECK: %[[FIELD:.*]] = arith.trunci %[[HIGH]] : i64 to i3
// CHECK: arith.cmpi eq, %[[FIELD]], %c1_i3
// CHECK: arith.cmpi eq, %[[FIELD]], %c2_i3
// CHECK: cf.cond_br
// CHECK: simulation.random.solve
!three = !talos.integral<3, false, false, 2 : 0, bit>
!array = !simulation.unpacked_array<0 : 1 x i3>
#one = #simulation.random_pattern<mask = 7 : i64, value = 1 : i64>
#two = #simulation.random_pattern<mask = 7 : i64, value = 2 : i64>
!c = !simulation.class_handle<@__talos_class_C>
simulation.design @fixed_domains {
  simulation.class.decl @__talos_class_C id 1 <{
    debug_name = "C", is_abstract = false, is_final = false, is_interface = false
  }> {
    simulation.constraint_mode_field = @blocks, simulation.random_mode_field = @mode,
    simulation.random_state_field = @state, simulation.random_increment_field = @inc
  }
  simulation.class.field @x of @__talos_class_C at 0 : !array <{debug_name = "x", is_static = false, is_weak = false}>
  simulation.class.field @mode of @__talos_class_C at 1 : i64 <{debug_name = "__talos_rand_mode", is_static = false, is_weak = false}>
  simulation.class.field @blocks of @__talos_class_C at 2 : i64 <{debug_name = "__talos_constraint_mode", is_static = false, is_weak = false}>
  simulation.class.field @state of @__talos_class_C at 3 : i64 <{debug_name = "__talos_rng_state", is_static = false, is_weak = false}>
  simulation.class.field @inc of @__talos_class_C at 4 : i64 <{debug_name = "__talos_rng_increment", is_static = false, is_weak = false}>
  simulation.class.field @elements of @__talos_class_C at 5 : i2 <{debug_name = "element_modes", is_static = false, is_weak = false}>
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : !c design hierarchy "top.c"
  simulation.code_unit.decl 1 in 0 initial hierarchy "top"
  simulation.func private @test(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %c: !simulation.ref<!c> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
      <{code_unit_id = 1 : i64, entry_kind = 1 : i32}> attributes {
        simulation.bindings = [#simulation.argument_binding<path = "top.c", argument = 1, kind = direct, copyOut = false>]
      } {
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32}> attributes {
          simulation.constraint_mode_static_storages = array<i64: -1>,
          simulation.random_constraint_count = 1 : i32, simulation.random_container_properties = [],
          simulation.random_fixed_constraint_modes = 1 : i64,
          simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [],
          simulation.random_fixed_domains = array<i1: true, false>,
          simulation.random_properties = [#simulation.random_property<field = @x, type = !array, width = 6, modeIndex = 0, isSigned = false, isRandC = false,
            elementModeField = @elements, elementWidth = 3, domains = [
              #simulation.random_domain<offset = 0, width = 3, patterns = [#one, #two]>,
              #simulation.random_domain<offset = 3, width = 3, patterns = [#one, #two]>]>],
          simulation.random_receiver_index = 0 : i32, simulation.random_recursive_alias_guards = [],
          simulation.random_total_width = 6 : i64, simulation.randomize, simulation.randomize_plan_class = @__talos_class_C} {
        talos.sv.expression.named_value <{node_id = 3 : i64, referenced_path = "top.c", referenced_symbol = @c, semantic_type = !talos.class_handle<@C>}> {}
        talos.sv.constraint.list <{item_count = 1 : i64, node_id = 4 : i64}> attributes {simulation.random_constraint_block = 0 : i32} {
          talos.sv.constraint.expression <{is_soft = false, node_id = 5 : i64}> {
            talos.sv.expression.binary_op <{node_id = 6 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
              talos.sv.expression.element_select <{node_id = 7 : i64, semantic_type = !three}> attributes {simulation.random_variable_bit_offset = 3 : i64} {
                talos.sv.expression.named_value <{node_id = 8 : i64, referenced_path = "C::x", referenced_symbol = @x, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !three>}> attributes {simulation.random_variable = 0 : i32} {}
                talos.sv.expression.integer_literal <{constant_value = "0", node_id = 9 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
              }
              talos.sv.expression.integer_literal <{constant_value = "3'd5", node_id = 10 : i64, semantic_type = !three}> {}
            }
          }
        }
      }
    }
    simulation.return
  }
}
