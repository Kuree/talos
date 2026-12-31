// REQUIRES: z3
// RUN: talos-opt %s --pass-pipeline='builtin.module(talos-sim-prepare-unit-lowering,simulation.design(simulation.func(talos-sim-lower-unit)),canonicalize)' | FileCheck %s

// The child has several fields. Only x occurs in the constraint (18.5.8,
// 18.8). Freezing scratch cannot invalidate the proposal x == 7.
!int = !talos.integral<32, true, false, 31 : 0, int>
!bit = !talos.integral<1, false, false, 0 : 0, bit>
!parent = !simulation.class_handle<@__talos_class_P>
!child = !simulation.class_handle<@C>

!packed = !simulation.packed_array<64 : 0 x i1>
!words = !simulation.unpacked_array<1 : 0 x !simulation.logic<65>>
!record = !simulation.packed_struct<[
  #simulation.field<name = "bits", type = i16, ordinal = 0, packedOffset = 0>
]>
!choice = !simulation.packed_union<fields = [
  #simulation.field<name = "bits", type = !simulation.logic<129>, ordinal = 0, packedOffset = 0>
], isTagged = false>

simulation.design @inputs {
  simulation.class.decl @C id 1 <{debug_name = "C", is_abstract = false, is_final = false, is_interface = false}> {
    simulation.random_mode_field = @child_mode
  }
  simulation.class.field @scratch of @C at 0 : i32 <{debug_name = "scratch", is_static = false, is_weak = false}>
  simulation.class.field @x of @C at 1 : i32 <{debug_name = "x", is_static = false, is_weak = false}>
  simulation.class.field @child_mode of @C at 2 : i64 <{debug_name = "__talos_rand_mode", is_static = false, is_weak = false}>
  simulation.class.field @packed of @C at 3 : !packed <{debug_name = "packed", is_static = false, is_weak = false}>
  simulation.class.field @words of @C at 4 : !words <{debug_name = "words", is_static = false, is_weak = false}>
  simulation.class.field @record of @C at 5 : !record <{debug_name = "record", is_static = false, is_weak = false}>
  simulation.class.field @choice of @C at 6 : !choice <{debug_name = "choice", is_static = false, is_weak = false}>
  simulation.class.decl @__talos_class_P id 2 <{debug_name = "P", is_abstract = false, is_final = false, is_interface = false}> {
    simulation.constraint_mode_field = @blocks, simulation.random_mode_field = @mode,
    simulation.random_state_field = @state, simulation.random_increment_field = @increment
  }
  simulation.class.field @child of @__talos_class_P at 0 : !child <{debug_name = "child", is_static = false, is_weak = false}>
  simulation.class.field @mode of @__talos_class_P at 1 : i64 <{debug_name = "__talos_rand_mode", is_static = false, is_weak = false}>
  simulation.class.field @blocks of @__talos_class_P at 2 : i64 <{debug_name = "__talos_constraint_mode", is_static = false, is_weak = false}>
  simulation.class.field @state of @__talos_class_P at 3 : i64 <{debug_name = "__talos_rng_state", is_static = false, is_weak = false}>
  simulation.class.field @increment of @__talos_class_P at 4 : i64 <{debug_name = "__talos_rng_increment", is_static = false, is_weak = false}>
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : !parent design hierarchy "top.p"
  simulation.code_unit.decl 1 in 0 initial hierarchy "top"

  // CHECK-LABEL: simulation.func private @top
  // CHECK: %[[CHILD:.*]] = simulation.managed.load {{.*}} -> !simulation.class_handle<@C>
  // CHECK: simulation.managed.is_null %[[CHILD]]
  // CHECK-NOT: simulation.class.id
  // CHECK: simulation.class.field_ref %[[CHILD]][@scratch]
  // CHECK: simulation.class.field_ref %[[CHILD]][@child_mode]
  // CHECK-NOT: simulation.managed.is_null
  // CHECK: simulation.class.field_ref %[[CHILD]][@x]
  // CHECK: simulation.class.field_ref %[[CHILD]][@packed]
  // CHECK: simulation.class.field_ref %[[CHILD]][@words]
  // CHECK: simulation.class.field_ref %[[CHILD]][@record]
  // CHECK: simulation.class.field_ref %[[CHILD]][@choice]
  // CHECK-NOT: simulation.class.id
  // CHECK-NOT: simulation.managed.is_null
  // CHECK: simulation.random.solve
  simulation.func private @top(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %p: !simulation.ref<!parent> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
      <{code_unit_id = 1 : i64, entry_kind = 1 : i32}> attributes {
        simulation.bindings = [#simulation.argument_binding<path = "top.p", argument = 1, kind = direct, copyOut = false>]
      } {
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {
          simulation.constraint_mode_static_storages = array<i64: -1>,
          simulation.random_constraint_count = 1 : i32, simulation.random_container_properties = [],
          simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [],
          simulation.random_properties = [
              #simulation.random_property<field = @scratch, type = i32, width = 32, modeIndex = 0, isSigned = true, isRandC = false, nested = <field = @child, concrete = <@C>, storage = <@C>, outerModeIndex = 0>>,
              #simulation.random_property<field = @x, type = i32, width = 32, modeIndex = 0, isSigned = true, isRandC = false, nested = <field = @child, concrete = <@C>, storage = <@C>, outerModeIndex = 1>>,
              #simulation.random_property<field = @packed, type = !packed, width = 65, modeIndex = 0, isSigned = false, isRandC = false, nested = <field = @child, concrete = <@C>, storage = <@C>, outerModeIndex = 2>>,
              #simulation.random_property<field = @words, type = !words, width = 130, modeIndex = 0, isSigned = false, isRandC = false, nested = <field = @child, concrete = <@C>, storage = <@C>, outerModeIndex = 3>>,
              #simulation.random_property<field = @record, type = !record, width = 16, modeIndex = 0, isSigned = false, isRandC = false, nested = <field = @child, concrete = <@C>, storage = <@C>, outerModeIndex = 4>>,
              #simulation.random_property<field = @choice, type = !choice, width = 129, modeIndex = 0, isSigned = false, isRandC = false, nested = <field = @child, concrete = <@C>, storage = <@C>, outerModeIndex = 5>>],
          simulation.random_receiver_index = 0 : i32, simulation.random_recursive_alias_guards = [],
          simulation.random_total_width = 404 : i64, simulation.randomize, simulation.randomize_plan_class = @__talos_class_P} {
        talos.sv.expression.named_value <{node_id = 3 : i64, referenced_path = "top.p", referenced_symbol = @p, semantic_type = !talos.class_handle<@P>}> {}
        talos.sv.constraint.list <{item_count = 1 : i64, node_id = 4 : i64}> attributes {simulation.random_constraint_block = 0 : i32} {
          talos.sv.constraint.expression <{is_soft = false, node_id = 5 : i64}> {
            talos.sv.expression.binary_op <{node_id = 6 : i64, operator_kind = 9 : i32, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 7 : i64, referenced_path = "C::x", referenced_symbol = @x, semantic_type = !int}> attributes {is_signed = true, simulation.random_variable = 1 : i32} {}
              talos.sv.expression.integer_literal <{constant_value = "7", node_id = 8 : i64, semantic_type = !int}> attributes {is_signed = true} {}
            }
          }
        }
      }
    }
    simulation.return
  }
}
