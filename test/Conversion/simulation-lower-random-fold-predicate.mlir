// REQUIRES: z3
// RUN: talos-opt %s --pass-pipeline='builtin.module(talos-sim-prepare-unit-lowering,simulation.design(simulation.func(talos-sim-lower-unit),talos-sim-merge-unit-outlines),canonicalize)' 2>&1 | FileCheck %s

// The predicate has no run-time input. Keep the block index when folding
// so the fixed-mode proof can eliminate the search (18.6.1, 18.9).
// CHECK: warning: these constraints cannot all hold
// CHECK: simulation.func private @test
// CHECK-NOT: simulation.random.solve
// CHECK: simulation.return
!c = !simulation.class_handle<@__talos_class_C>
simulation.design @fold {
  simulation.class.decl @__talos_class_C id 1 <{
    debug_name = "C", is_abstract = false, is_final = false, is_interface = false,
    random_constraint_template = @k
  }> {
    simulation.constraint_mode_field = @blocks, simulation.random_mode_field = @mode,
    simulation.random_state_field = @state, simulation.random_increment_field = @inc
  }
  simulation.class.field @x of @__talos_class_C at 0 : i32 <{debug_name = "x", is_static = false, is_weak = false}>
  simulation.class.field @mode of @__talos_class_C at 1 : i64 <{debug_name = "__talos_rand_mode", is_static = false, is_weak = false}>
  simulation.class.field @blocks of @__talos_class_C at 2 : i64 <{debug_name = "__talos_constraint_mode", is_static = false, is_weak = false}>
  simulation.class.field @state of @__talos_class_C at 3 : i64 <{debug_name = "__talos_rng_state", is_static = false, is_weak = false}>
  simulation.class.field @inc of @__talos_class_C at 4 : i64 <{debug_name = "__talos_rng_increment", is_static = false, is_weak = false}>
  simulation.random.constraint_template @k of @__talos_class_C <{
    constraint_blocks = [#simulation.random_constraint_block_reference<kind = object_block, index = 0 : i32>]
  }> attributes {sym_visibility = "private"} {
    %zero = arith.constant 0 : i32
    %test = arith.cmpi ne, %zero, %zero : i32
    simulation.random.hard_constraint %test block 0
  }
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
          simulation.random_properties = [#simulation.random_property<field = @x, type = i32, width = 32, modeIndex = 0, isSigned = true, isRandC = false>],
          simulation.random_receiver_index = 0 : i32, simulation.random_recursive_alias_guards = [],
          simulation.random_total_width = 32 : i64, simulation.randomize, simulation.randomize_constraint_template = @k, simulation.randomize_plan_class = @__talos_class_C} {
        talos.sv.expression.named_value <{node_id = 3 : i64, referenced_path = "top.c", referenced_symbol = @c, semantic_type = !talos.class_handle<@C>}> {}
      }
    }
    simulation.return
  }
}
