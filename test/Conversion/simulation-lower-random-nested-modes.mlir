// REQUIRES: z3
// RUN: talos-opt %s --pass-pipeline='builtin.module(talos-sim-prepare-unit-lowering,simulation.design(simulation.func(talos-sim-lower-unit)),canonicalize)' | FileCheck %s

// A child whose constrained fields all have a known solution (18.5.8, 18.8).
// The usual calls end after one comparison of the mode masks, or after one
// check with the kept values. The state of the generator is stored on each way
// out, and the start of the search is drawn only where the search begins.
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
  simulation.code_unit.decl 2 in 0 initial hierarchy "top"
  simulation.code_unit.decl 3 in 0 initial hierarchy "top"

  // CHECK-LABEL: simulation.func private @both
  // CHECK: %[[ACTIVE:.*]] = arith.cmpi eq, {{.*}}, %c-1_i64 : i64
  // CHECK: cf.cond_br {{.*}} weights([1024, 1]), ^[[PLAN:bb[0-9]+]], ^[[MASKED:bb[0-9]+]]
  // CHECK: ^[[MASKED]]:
  // CHECK-NEXT: simulation.managed.store {{.*}} : i64, !simulation.managed_ref<i64, @__talos_class_P>
  // CHECK: ^[[PLAN]]:
  // CHECK-NOT: simulation.managed.store
  // CHECK: cf.cond_br %[[ACTIVE]] weights([1024, 1]), ^[[DONE:bb[0-9]+]]({{.*}}), ^[[KEPT:bb[0-9]+]]
  // CHECK: ^[[DONE]](%{{.*}}: i64):
  // CHECK-NEXT: simulation.managed.store {{.*}} : i64, !simulation.managed_ref<i64, @__talos_class_P>
  // CHECK-NEXT: cf.br
  // CHECK: ^[[KEPT]]:
  // CHECK-NOT: simulation.managed.store
  // CHECK: cf.cond_br {{.*}} weights([1024, 1]), ^[[DONE]]({{.*}}), ^[[ABSENT:bb[0-9]+]]
  // CHECK: ^[[ABSENT]]:
  // CHECK-NOT: simulation.managed.store
  // CHECK: cf.cond_br {{.*}}, ^[[DONE]]({{.*}}), ^[[SEARCH:bb[0-9]+]]
  // CHECK: ^[[SEARCH]]:
  // CHECK-NEXT: simulation.managed.store {{.*}} : i64, !simulation.managed_ref<i64, @__talos_class_P>
  // CHECK: arith.shrui
  // CHECK: cf.br
  simulation.func private @both(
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
              #simulation.random_property<field = @scratch, type = i32, width = 32, modeIndex = 0, isSigned = false, isRandC = false, nested = <field = @child, concrete = <@C>, storage = <@C>, outerModeIndex = 0>>,
              #simulation.random_property<field = @x, type = i32, width = 32, modeIndex = 0, isSigned = false, isRandC = false, nested = <field = @child, concrete = <@C>, storage = <@C>, outerModeIndex = 1>>],
          simulation.random_receiver_index = 0 : i32, simulation.random_recursive_alias_guards = [],
          simulation.random_total_width = 64 : i64, simulation.randomize, simulation.randomize_plan_class = @__talos_class_P} {
        talos.sv.expression.named_value <{node_id = 3 : i64, referenced_path = "top.p", referenced_symbol = @p, semantic_type = !talos.class_handle<@P>}> {}
        talos.sv.constraint.list <{item_count = 2 : i64, node_id = 4 : i64}> attributes {simulation.random_constraint_block = 0 : i32} {
          talos.sv.constraint.expression <{is_soft = false, node_id = 5 : i64}> {
            talos.sv.expression.binary_op <{node_id = 6 : i64, operator_kind = 9 : i32, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 7 : i64, referenced_path = "C::scratch", referenced_symbol = @scratch, semantic_type = !int}> attributes {is_signed = true, simulation.random_variable = 0 : i32} {}
              talos.sv.expression.integer_literal <{constant_value = "5", node_id = 8 : i64, semantic_type = !int}> attributes {is_signed = true} {}
            }
          }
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

  // The mode of the record does not matter: no constraint reads it.
  // CHECK-LABEL: simulation.func private @one
  // CHECK: %[[ACTIVE:.*]] = arith.cmpi eq, {{.*}}, %c4294967295_i64 : i64
  // CHECK: cf.cond_br {{.*}} weights([1024, 1]), ^[[PLAN:bb[0-9]+]], ^[[MASKED:bb[0-9]+]]
  // CHECK: ^[[MASKED]]:
  // CHECK-NEXT: simulation.managed.store {{.*}} : i64, !simulation.managed_ref<i64, @__talos_class_P>
  // CHECK: ^[[PLAN]]:
  // CHECK-NOT: simulation.managed.store
  // CHECK: cf.cond_br %[[ACTIVE]] weights([1024, 1]), ^[[DONE:bb[0-9]+]]({{.*}}), ^[[KEPT:bb[0-9]+]]
  // CHECK: ^[[DONE]](%{{.*}}: i64):
  // CHECK-NEXT: simulation.managed.store {{.*}} : i64, !simulation.managed_ref<i64, @__talos_class_P>
  // CHECK-NEXT: cf.br
  // CHECK: ^[[KEPT]]:
  // CHECK-NOT: simulation.managed.store
  // CHECK: cf.cond_br {{.*}} weights([1024, 1]), ^[[DONE]]({{.*}}), ^[[ABSENT:bb[0-9]+]]
  // CHECK: ^[[ABSENT]]:
  // CHECK-NOT: simulation.managed.store
  // CHECK: cf.cond_br {{.*}}, ^[[DONE]]({{.*}}), ^[[SEARCH:bb[0-9]+]]
  // CHECK: ^[[SEARCH]]:
  // CHECK-NEXT: simulation.managed.store {{.*}} : i64, !simulation.managed_ref<i64, @__talos_class_P>
  // CHECK: arith.shrui
  // CHECK: cf.br
  simulation.func private @one(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %p: !simulation.ref<!parent> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
      <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> attributes {
        simulation.bindings = [#simulation.argument_binding<path = "top.p", argument = 1, kind = direct, copyOut = false>]
      } {
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {
          simulation.constraint_mode_static_storages = array<i64: -1>,
          simulation.random_constraint_count = 1 : i32, simulation.random_container_properties = [],
          simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [],
          simulation.random_properties = [
              #simulation.random_property<field = @x, type = i32, width = 32, modeIndex = 0, isSigned = false, isRandC = false, nested = <field = @child, concrete = <@C>, storage = <@C>, outerModeIndex = 1>>,
              #simulation.random_property<field = @record, type = !record, width = 16, modeIndex = 0, isSigned = false, isRandC = false, nested = <field = @child, concrete = <@C>, storage = <@C>, outerModeIndex = 4>>],
          simulation.random_receiver_index = 0 : i32, simulation.random_recursive_alias_guards = [],
          simulation.random_total_width = 48 : i64, simulation.randomize, simulation.randomize_plan_class = @__talos_class_P} {
        talos.sv.expression.named_value <{node_id = 3 : i64, referenced_path = "top.p", referenced_symbol = @p, semantic_type = !talos.class_handle<@P>}> {}
        talos.sv.constraint.list <{item_count = 1 : i64, node_id = 4 : i64}> attributes {simulation.random_constraint_block = 0 : i32} {
          talos.sv.constraint.expression <{is_soft = false, node_id = 5 : i64}> {
            talos.sv.expression.binary_op <{node_id = 6 : i64, operator_kind = 9 : i32, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 7 : i64, referenced_path = "C::x", referenced_symbol = @x, semantic_type = !int}> attributes {is_signed = true, simulation.random_variable = 0 : i32} {}
              talos.sv.expression.integer_literal <{constant_value = "7", node_id = 8 : i64, semantic_type = !int}> attributes {is_signed = true} {}
            }
          }
        }
      }
    }
    simulation.return
  }

  // Masks of more than one word have no cheap comparison. The flags of the
  // fields decide, and the state is stored first.
  // CHECK-LABEL: simulation.func private @wide
  // CHECK: cf.cond_br {{.*}} weights([1024, 1]), ^[[PLAN:bb[0-9]+]], ^{{.*}}
  // CHECK: ^[[PLAN]]:
  // CHECK-NEXT: simulation.managed.store {{.*}} : i64, !simulation.managed_ref<i64, @__talos_class_P>
  // CHECK: cf.cond_br %{{[0-9]+}}, ^[[DONE:bb[0-9]+]]({{.*}} : i97), ^[[KEPT:bb[0-9]+]]
  // CHECK: ^[[DONE]](%{{.*}}: i97):
  // CHECK: ^[[KEPT]]:
  // CHECK: cf.cond_br {{.*}} weights([1024, 1]), ^[[DONE]]({{.*}}), ^{{.*}}
  simulation.func private @wide(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %p: !simulation.ref<!parent> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
      <{code_unit_id = 3 : i64, entry_kind = 1 : i32}> attributes {
        simulation.bindings = [#simulation.argument_binding<path = "top.p", argument = 1, kind = direct, copyOut = false>]
      } {
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {
          simulation.constraint_mode_static_storages = array<i64: -1>,
          simulation.random_constraint_count = 1 : i32, simulation.random_container_properties = [],
          simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [],
          simulation.random_properties = [
              #simulation.random_property<field = @x, type = i32, width = 32, modeIndex = 0, isSigned = false, isRandC = false, nested = <field = @child, concrete = <@C>, storage = <@C>, outerModeIndex = 1>>,
              #simulation.random_property<field = @packed, type = !packed, width = 65, modeIndex = 0, isSigned = false, isRandC = false, nested = <field = @child, concrete = <@C>, storage = <@C>, outerModeIndex = 2>>],
          simulation.random_receiver_index = 0 : i32, simulation.random_recursive_alias_guards = [],
          simulation.random_total_width = 97 : i64, simulation.randomize, simulation.randomize_plan_class = @__talos_class_P} {
        talos.sv.expression.named_value <{node_id = 3 : i64, referenced_path = "top.p", referenced_symbol = @p, semantic_type = !talos.class_handle<@P>}> {}
        talos.sv.constraint.list <{item_count = 1 : i64, node_id = 4 : i64}> attributes {simulation.random_constraint_block = 0 : i32} {
          talos.sv.constraint.expression <{is_soft = false, node_id = 5 : i64}> {
            talos.sv.expression.binary_op <{node_id = 6 : i64, operator_kind = 9 : i32, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 7 : i64, referenced_path = "C::x", referenced_symbol = @x, semantic_type = !int}> attributes {is_signed = true, simulation.random_variable = 0 : i32} {}
              talos.sv.expression.integer_literal <{constant_value = "7", node_id = 8 : i64, semantic_type = !int}> attributes {is_signed = true} {}
            }
          }
        }
      }
    }
    simulation.return
  }
}
