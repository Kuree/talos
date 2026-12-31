// RUN: talos-opt %s --pass-pipeline='builtin.module(talos-sim-prepare-unit-lowering,simulation.design(simulation.func(talos-sim-lower-unit)))' | FileCheck %s

// IEEE 1800-2023 18.3. The state input of a scope constraint is checked
// before sampling, including when it is wider than two words. A known value
// needs one comparison and one branch, and the message is outside of its path.
!logic = !talos.integral<1, false, true, 0 : 0, logic>
!wide = !talos.ranged_packed_array<129 : 0 x !logic>
!bit = !talos.integral<1, false, false, 0 : 0, bit>
!nibble = !talos.ranged_packed_array<3 : 0 x !logic>
!bits = !talos.ranged_packed_array<3 : 0 x !bit>
!s_nibble = !simulation.packed_array<3 : 0 x !simulation.logic<1>>
!s_bits = !simulation.packed_array<3 : 0 x i1>
!word = !simulation.packed_array<129 : 0 x !simulation.logic<1>>
simulation.design @symbols {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : !word design hierarchy "top.v"
  simulation.storage.decl 1 in 0 : !s_nibble design hierarchy "top.arm"
  simulation.storage.decl 2 in 0 : i1 design hierarchy "top.g"
  simulation.storage.decl 3 in 0 : !s_bits design hierarchy "top.r"
  simulation.code_unit.decl 1 in 0 initial hierarchy "top"
  simulation.code_unit.decl 2 in 0 initial hierarchy "top.conditional"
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

  // r == (g ? arm : 2): an x or z in the arm is an error if g selects it
  // (18.3, 18.5.12).
  // CHECK-LABEL: simulation.func private @conditional
  // CHECK: %[[G:.*]] = simulation.ref.load %arg2
  // CHECK: %[[KNOWN:.*]] = simulation.logic.compare case_eq
  // CHECK: %[[YES:.*]] = arith.cmpi ne, %[[G]]
  // CHECK: %[[YES:.*]] = arith.cmpi ne, %[[G]]
  // CHECK: %[[NO:.*]] = arith.xori %[[YES]]
  // CHECK: %[[VALID:.*]] = arith.ori %[[NO]], %[[KNOWN]]
  // CHECK: cf.cond_br %[[VALID]] weights([1024, 1])
  simulation.func private @conditional(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %arm: !simulation.ref<!s_nibble> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64},
      %g: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64},
      %r: !simulation.ref<!s_bits> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64})
      <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> attributes {
        simulation.bindings = [
          #simulation.argument_binding<path = "top.arm", argument = 1, kind = direct, copyOut = false>,
          #simulation.argument_binding<path = "top.g", argument = 2, kind = direct, copyOut = false>,
          #simulation.argument_binding<path = "top.r", argument = 3, kind = direct, copyOut = false>]
      } {
    talos.sv.statement.expression_statement <{node_id = 9 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 10 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32}> attributes {
          simulation.constraint_mode_static_storages = array<i64>,
          simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [],
          simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [],
          simulation.random_properties = [#simulation.random_property<path = "top.r", symbol = @r, type = !s_bits, width = 4, modeIndex = 0, isSigned = false, isRandC = false>],
          simulation.random_recursive_alias_guards = [],
          simulation.random_total_width = 4 : i64, simulation.randomize,
          simulation.randomize_explicit_properties, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 1 : i64, node_id = 11 : i64}> {
          talos.sv.constraint.expression <{is_soft = false, node_id = 12 : i64}> {
            talos.sv.expression.binary_op <{node_id = 13 : i64, operator_kind = 9 : i32, semantic_type = !logic}> {
              talos.sv.expression.conversion <{node_id = 14 : i64, semantic_type = !nibble}> attributes {is_implicit = true} {
                talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.r", referenced_symbol = @r, semantic_type = !bits}> attributes {simulation.random_variable = 0 : i32} {}
              }
              talos.sv.expression.conditional_op <{condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, node_id = 16 : i64, semantic_type = !nibble}> {
                talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "top.g", referenced_symbol = @g, semantic_type = !bit}> {}
                talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.arm", referenced_symbol = @arm, semantic_type = !nibble}> {}
                talos.sv.expression.integer_literal <{constant_value = "4'd2", node_id = 19 : i64, semantic_type = !nibble}> {}
              }
            }
          } loc("state.sv":7:9)
        }
      }
    }
    simulation.return
  }
}
