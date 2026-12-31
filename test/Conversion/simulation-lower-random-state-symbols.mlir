// RUN: talos-opt %s --pass-pipeline='builtin.module(talos-sim-prepare-unit-lowering,simulation.design(simulation.func(talos-sim-lower-unit)))' | FileCheck %s

// IEEE 1800-2023 18.3. The state input of a scope constraint is checked
// before sampling, including when it is wider than two words. A known value
// needs one comparison and one branch, and the message is outside of its path.
!logic = !talos.integral<1, false, true, 0 : 0, logic>
!wide = !talos.ranged_packed_array<129 : 0 x !logic>
!word = !simulation.packed_array<129 : 0 x !simulation.logic<1>>
simulation.design @symbols {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : !word design hierarchy "top.v"
  simulation.code_unit.decl 1 in 0 initial hierarchy "top"
  // CHECK-LABEL: simulation.func private @check
  // CHECK: %[[BITS:.*]] = simulation.logic.to_bits %[[VALUE:.*]] : !simulation.logic<130> -> i130
  // CHECK: %[[KNOWN:.*]] = simulation.logic.from_bits %[[BITS]]
  // CHECK: %[[VALID:.*]] = simulation.logic.compare case_eq %[[VALUE]], %[[KNOWN]]
  // CHECK-NOT: cf.cond_br
  // CHECK: cf.cond_br %[[VALID]] weights([1024, 1]), ^[[SOLVE:bb[0-9]+]], ^[[REPORT:bb[0-9]+]]
  // CHECK: ^[[REPORT]]:
  // CHECK: ^[[SOLVE]]:
  // CHECK: %[[FIRST:.*]] = simulation.static.once
  // CHECK-NEXT: cf.cond_br %[[FIRST]], ^[[ERROR:bb[0-9]+]], ^[[NEXT:bb[0-9]+]]
  // CHECK: ^[[ERROR]]:
  // CHECK: simulation.error
  // CHECK: state.sv:6:9: error: constraint state contains X or Z
  // CHECK: cf.br ^[[NEXT]]
  simulation.func private @check(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %v: !simulation.ref<!word> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
      <{code_unit_id = 1 : i64, entry_kind = 1 : i32}> attributes {
        simulation.bindings = [#simulation.argument_binding<path = "top.v", argument = 1, kind = direct, copyOut = false>]
      } {
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32}> attributes {
          simulation.constraint_mode_static_storages = array<i64>,
          simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [],
          simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [],
          simulation.random_properties = [], simulation.random_recursive_alias_guards = [],
          simulation.random_total_width = 0 : i64, simulation.randomize,
          simulation.randomize_explicit_properties, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 1 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.expression <{is_soft = false, node_id = 4 : i64}> {
            talos.sv.expression.binary_op <{node_id = 5 : i64, operator_kind = 9 : i32, semantic_type = !logic}> {
              talos.sv.expression.named_value <{node_id = 6 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !wide}> {}
              talos.sv.expression.integer_literal <{constant_value = "130'd0", node_id = 7 : i64, semantic_type = !wide}> {}
            }
          } loc("state.sv":6:9)
        }
      }
    }
    simulation.return
  }
}
