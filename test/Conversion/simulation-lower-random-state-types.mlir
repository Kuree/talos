// RUN: talos-opt %s --pass-pipeline='builtin.module(talos-sim-prepare-unit-lowering,simulation.design(simulation.func(talos-sim-lower-unit,cse)))' | FileCheck %s

// IEEE 1800-2023 18.3, 18.5.12. Each kind of value that a constraint reads, and
// each kind of reader, tests its x and z bits once, with one message. A two-state
// value and one that was converted to two states need no test.
!logic = !talos.integral<1, false, true, 0 : 0, logic>
!bit = !talos.integral<1, false, false, 0 : 0, bit>
!int = !talos.integral<32, true, false, 31 : 0, int>
!nibble = !talos.ranged_packed_array<3 : 0 x !logic>
!bits = !talos.ranged_packed_array<3 : 0 x !bit>
!wide = !talos.ranged_packed_array<69 : 0 x !logic>
!matrix = !talos.ranged_packed_array<1 : 0 x !nibble>
!half = !talos.ranged_packed_array<1 : 0 x !logic>
!halfbits = !talos.ranged_packed_array<1 : 0 x !bit>
!packed = !talos.source_aggregate<"top", true, false, false, false, true, false, 4, 4, 4, 0, [{name = "hi", ordinal = 0 : i32, packed_offset = 2 : i64, rand_mode = 0 : i32, type = !half}, {name = "lo", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !halfbits}]>
!union = !talos.source_aggregate<"top", true, true, false, false, true, false, 4, 4, 4, 0, [{name = "whole", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !nibble}, {name = "parts", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !packed}]>
!record = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 8, 8, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !nibble}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !bits}]>
!s_nibble = !simulation.packed_array<3 : 0 x !simulation.logic<1>>
!s_bits = !simulation.packed_array<3 : 0 x i1>
!s_packed = !simulation.packed_struct<[#simulation.field<name = "hi", type = !simulation.packed_array<1 : 0 x !simulation.logic<1>>, ordinal = 0, packedOffset = 2>, #simulation.field<name = "lo", type = !simulation.packed_array<1 : 0 x i1>, ordinal = 1, packedOffset = 0>]>
!s_union = !simulation.packed_union<fields = [#simulation.field<name = "whole", type = !s_nibble, ordinal = 0, packedOffset = 0>, #simulation.field<name = "parts", type = !s_packed, ordinal = 1, packedOffset = 0>], isTagged = false>
!s_record = !simulation.unpacked_struct<[#simulation.field<name = "a", type = !s_nibble, ordinal = 0, packedOffset = 0>, #simulation.field<name = "b", type = !s_bits, ordinal = 1, packedOffset = 0>]>

simulation.design @types {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : !s_nibble design hierarchy "packed.v"
  simulation.storage.decl 1 in 0 : !simulation.packed_array<69 : 0 x !simulation.logic<1>> design hierarchy "wide.v"
  simulation.storage.decl 2 in 0 : !simulation.packed_array<1 : 0 x !s_nibble> design hierarchy "matrix.v"
  simulation.storage.decl 3 in 0 : !s_packed design hierarchy "packed_struct.v"
  simulation.storage.decl 4 in 0 : !s_union design hierarchy "packed_union.v"
  simulation.storage.decl 5 in 0 : !s_record design hierarchy "member.v"
  simulation.storage.decl 6 in 0 : !s_record design hierarchy "other_member.v"
  simulation.storage.decl 7 in 0 : !s_bits design hierarchy "two_state.v"
  simulation.storage.decl 8 in 0 : !simulation.dynamic_array<!s_nibble> design hierarchy "dynamic_array.v"
  simulation.storage.decl 9 in 0 : !simulation.queue<!s_nibble, 0> design hierarchy "queue.v"
  simulation.storage.decl 10 in 0 : !simulation.assoc_array<i32, !s_nibble, true, false> design hierarchy "associative_array.v"
  simulation.storage.decl 11 in 0 : !simulation.queue<!s_bits, 0> design hierarchy "two_state_queue.v"
  simulation.storage.decl 12 in 0 : !simulation.unpacked_array<0 : 1 x !s_nibble> design hierarchy "unpacked_array.v"
  simulation.storage.decl 13 in 0 : !s_nibble design hierarchy "set_member.v"
  simulation.storage.decl 14 in 0 : !s_nibble design hierarchy "set_bound.v"
  simulation.storage.decl 15 in 0 : !s_nibble design hierarchy "implication.v"
  simulation.storage.decl 16 in 0 : !s_nibble design hierarchy "condition.v"
  simulation.storage.decl 17 in 0 : !s_nibble design hierarchy "operator.v"
  simulation.storage.decl 18 in 0 : !s_nibble design hierarchy "selection.v"
  simulation.storage.decl 19 in 0 : !s_nibble design hierarchy "conversion.v"
  simulation.code_unit.decl 1 in 0 initial hierarchy "packed"
  simulation.code_unit.decl 2 in 0 initial hierarchy "wide"
  simulation.code_unit.decl 3 in 0 initial hierarchy "matrix"
  simulation.code_unit.decl 4 in 0 initial hierarchy "packed_struct"
  simulation.code_unit.decl 5 in 0 initial hierarchy "packed_union"
  simulation.code_unit.decl 6 in 0 initial hierarchy "member"
  simulation.code_unit.decl 7 in 0 initial hierarchy "other_member"
  simulation.code_unit.decl 8 in 0 initial hierarchy "two_state"
  simulation.code_unit.decl 9 in 0 initial hierarchy "dynamic_array"
  simulation.code_unit.decl 10 in 0 initial hierarchy "queue"
  simulation.code_unit.decl 11 in 0 initial hierarchy "associative_array"
  simulation.code_unit.decl 12 in 0 initial hierarchy "two_state_queue"
  simulation.code_unit.decl 13 in 0 initial hierarchy "unpacked_array"
  simulation.code_unit.decl 14 in 0 initial hierarchy "set_member"
  simulation.code_unit.decl 15 in 0 initial hierarchy "set_bound"
  simulation.code_unit.decl 16 in 0 initial hierarchy "implication"
  simulation.code_unit.decl 17 in 0 initial hierarchy "condition"
  simulation.code_unit.decl 18 in 0 initial hierarchy "operator"
  simulation.code_unit.decl 19 in 0 initial hierarchy "selection"
  simulation.code_unit.decl 20 in 0 initial hierarchy "conversion"

  // CHECK-LABEL: simulation.func private @packed(
  // CHECK: %[[KNOWN:.*]] = simulation.logic.compare case_eq
  // CHECK-NOT: compare case_eq
  // CHECK: simulation.error
  // CHECK: state.sv:1:9: error: constraint state contains X or Z
  // CHECK-NOT: simulation.error
  // CHECK: simulation.return
  simulation.func private @packed(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.ref<!s_nibble> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
      <{code_unit_id = 1 : i64, entry_kind = 1 : i32}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.v", argument = 1, kind = direct, copyOut = false>]} {
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {simulation.constraint_mode_static_storages = array<i64>, simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [], simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [], simulation.random_properties = [], simulation.random_recursive_alias_guards = [], simulation.random_total_width = 0 : i64, simulation.randomize, simulation.randomize_explicit_properties, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 1 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.expression <{is_soft = false, node_id = 4 : i64}> {
            talos.sv.expression.binary_op <{node_id = 5 : i64, operator_kind = 9 : i32, semantic_type = !logic}> {
              talos.sv.expression.named_value <{node_id = 6 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !nibble}> {}
              talos.sv.expression.integer_literal <{constant_value = "4'd0", node_id = 7 : i64, semantic_type = !nibble}> {}
            }
          } loc("state.sv":1:9)
        }
      }
    }
    simulation.return
  }

  // CHECK-LABEL: simulation.func private @wide(
  // CHECK: %[[KNOWN:.*]] = simulation.logic.compare case_eq
  // CHECK-NOT: compare case_eq
  // CHECK: simulation.error
  // CHECK: state.sv:2:9: error: constraint state contains X or Z
  // CHECK-NOT: simulation.error
  // CHECK: simulation.return
  simulation.func private @wide(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.ref<!simulation.packed_array<69 : 0 x !simulation.logic<1>>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
      <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.v", argument = 1, kind = direct, copyOut = false>]} {
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {simulation.constraint_mode_static_storages = array<i64>, simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [], simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [], simulation.random_properties = [], simulation.random_recursive_alias_guards = [], simulation.random_total_width = 0 : i64, simulation.randomize, simulation.randomize_explicit_properties, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 1 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.expression <{is_soft = false, node_id = 4 : i64}> {
            talos.sv.expression.binary_op <{node_id = 5 : i64, operator_kind = 9 : i32, semantic_type = !logic}> {
              talos.sv.expression.named_value <{node_id = 6 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !wide}> {}
              talos.sv.expression.integer_literal <{constant_value = "70'd0", node_id = 7 : i64, semantic_type = !wide}> {}
            }
          } loc("state.sv":2:9)
        }
      }
    }
    simulation.return
  }

  // CHECK-LABEL: simulation.func private @matrix(
  // CHECK: %[[KNOWN:.*]] = simulation.logic.compare case_eq
  // CHECK-NOT: compare case_eq
  // CHECK: simulation.error
  // CHECK: state.sv:3:9: error: constraint state contains X or Z
  // CHECK-NOT: simulation.error
  // CHECK: simulation.return
  simulation.func private @matrix(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.ref<!simulation.packed_array<1 : 0 x !s_nibble>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64})
      <{code_unit_id = 3 : i64, entry_kind = 1 : i32}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.v", argument = 1, kind = direct, copyOut = false>]} {
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {simulation.constraint_mode_static_storages = array<i64>, simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [], simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [], simulation.random_properties = [], simulation.random_recursive_alias_guards = [], simulation.random_total_width = 0 : i64, simulation.randomize, simulation.randomize_explicit_properties, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 1 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.expression <{is_soft = false, node_id = 4 : i64}> {
            talos.sv.expression.binary_op <{node_id = 5 : i64, operator_kind = 9 : i32, semantic_type = !logic}> {
              talos.sv.expression.named_value <{node_id = 6 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !matrix}> {}
              talos.sv.expression.integer_literal <{constant_value = "8'd0", node_id = 7 : i64, semantic_type = !matrix}> {}
            }
          } loc("state.sv":3:9)
        }
      }
    }
    simulation.return
  }

  // CHECK-LABEL: simulation.func private @packed_struct(
  // CHECK: %[[KNOWN:.*]] = simulation.logic.compare case_eq
  // CHECK-NOT: compare case_eq
  // CHECK: simulation.error
  // CHECK: state.sv:4:9: error: constraint state contains X or Z
  // CHECK-NOT: simulation.error
  // CHECK: simulation.return
  simulation.func private @packed_struct(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.ref<!s_packed> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64})
      <{code_unit_id = 4 : i64, entry_kind = 1 : i32}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.v", argument = 1, kind = direct, copyOut = false>]} {
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {simulation.constraint_mode_static_storages = array<i64>, simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [], simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [], simulation.random_properties = [], simulation.random_recursive_alias_guards = [], simulation.random_total_width = 0 : i64, simulation.randomize, simulation.randomize_explicit_properties, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 1 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.expression <{is_soft = false, node_id = 4 : i64}> {
            talos.sv.expression.binary_op <{node_id = 5 : i64, operator_kind = 9 : i32, semantic_type = !logic}> {
              talos.sv.expression.conversion <{node_id = 9 : i64, semantic_type = !nibble}> {
                talos.sv.expression.named_value <{node_id = 6 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !packed}> {}
              }
              talos.sv.expression.integer_literal <{constant_value = "4'd0", node_id = 7 : i64, semantic_type = !nibble}> {}
            }
          } loc("state.sv":4:9)
        }
      }
    }
    simulation.return
  }

  // CHECK-LABEL: simulation.func private @packed_union(
  // CHECK: %[[KNOWN:.*]] = simulation.logic.compare case_eq
  // CHECK-NOT: compare case_eq
  // CHECK: simulation.error
  // CHECK: state.sv:5:9: error: constraint state contains X or Z
  // CHECK-NOT: simulation.error
  // CHECK: simulation.return
  simulation.func private @packed_union(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.ref<!s_union> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64})
      <{code_unit_id = 5 : i64, entry_kind = 1 : i32}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.v", argument = 1, kind = direct, copyOut = false>]} {
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {simulation.constraint_mode_static_storages = array<i64>, simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [], simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [], simulation.random_properties = [], simulation.random_recursive_alias_guards = [], simulation.random_total_width = 0 : i64, simulation.randomize, simulation.randomize_explicit_properties, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 1 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.expression <{is_soft = false, node_id = 4 : i64}> {
            talos.sv.expression.binary_op <{node_id = 5 : i64, operator_kind = 9 : i32, semantic_type = !logic}> {
              talos.sv.expression.conversion <{node_id = 9 : i64, semantic_type = !nibble}> {
                talos.sv.expression.named_value <{node_id = 6 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !union}> {}
              }
              talos.sv.expression.integer_literal <{constant_value = "4'd0", node_id = 7 : i64, semantic_type = !nibble}> {}
            }
          } loc("state.sv":5:9)
        }
      }
    }
    simulation.return
  }

  // CHECK-LABEL: simulation.func private @member(
  // CHECK: %[[KNOWN:.*]] = simulation.logic.compare case_eq
  // CHECK-NOT: compare case_eq
  // CHECK: simulation.error
  // CHECK: state.sv:6:9: error: constraint state contains X or Z
  // CHECK-NOT: simulation.error
  // CHECK: simulation.return
  simulation.func private @member(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.ref<!s_record> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 5 : i64})
      <{code_unit_id = 6 : i64, entry_kind = 1 : i32}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.v", argument = 1, kind = direct, copyOut = false>]} {
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {simulation.constraint_mode_static_storages = array<i64>, simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [], simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [], simulation.random_properties = [], simulation.random_recursive_alias_guards = [], simulation.random_total_width = 0 : i64, simulation.randomize, simulation.randomize_explicit_properties, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 1 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.expression <{is_soft = false, node_id = 4 : i64}> {
            talos.sv.expression.binary_op <{node_id = 5 : i64, operator_kind = 9 : i32, semantic_type = !logic}> {
              talos.sv.expression.member_access <{node_id = 8 : i64, referenced_path = "top.a", referenced_symbol = @a, semantic_type = !nibble}> attributes {field_ordinal = 0 : i64, member_name = "a", packed_offset = 0 : i64} {
                talos.sv.expression.named_value <{node_id = 6 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !record}> {}
              }
              talos.sv.expression.integer_literal <{constant_value = "4'd0", node_id = 7 : i64, semantic_type = !nibble}> {}
            }
          } loc("state.sv":6:9)
        }
      }
    }
    simulation.return
  }

  // CHECK-LABEL: simulation.func private @other_member(
  // CHECK-NOT: compare case_eq
  // CHECK-NOT: simulation.error
  // CHECK: simulation.return
  simulation.func private @other_member(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.ref<!s_record> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 6 : i64})
      <{code_unit_id = 7 : i64, entry_kind = 1 : i32}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.v", argument = 1, kind = direct, copyOut = false>]} {
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {simulation.constraint_mode_static_storages = array<i64>, simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [], simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [], simulation.random_properties = [], simulation.random_recursive_alias_guards = [], simulation.random_total_width = 0 : i64, simulation.randomize, simulation.randomize_explicit_properties, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 1 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.expression <{is_soft = false, node_id = 4 : i64}> {
            talos.sv.expression.binary_op <{node_id = 5 : i64, operator_kind = 9 : i32, semantic_type = !bit}> {
              talos.sv.expression.member_access <{node_id = 8 : i64, referenced_path = "top.b", referenced_symbol = @b, semantic_type = !bits}> attributes {field_ordinal = 1 : i64, member_name = "b", packed_offset = 0 : i64} {
                talos.sv.expression.named_value <{node_id = 6 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !record}> {}
              }
              talos.sv.expression.integer_literal <{constant_value = "4'd0", node_id = 7 : i64, semantic_type = !bits}> {}
            }
          } loc("state.sv":7:9)
        }
      }
    }
    simulation.return
  }

  // CHECK-LABEL: simulation.func private @two_state(
  // CHECK-NOT: compare case_eq
  // CHECK-NOT: simulation.error
  // CHECK: simulation.return
  simulation.func private @two_state(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.ref<!s_bits> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 7 : i64})
      <{code_unit_id = 8 : i64, entry_kind = 1 : i32}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.v", argument = 1, kind = direct, copyOut = false>]} {
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {simulation.constraint_mode_static_storages = array<i64>, simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [], simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [], simulation.random_properties = [], simulation.random_recursive_alias_guards = [], simulation.random_total_width = 0 : i64, simulation.randomize, simulation.randomize_explicit_properties, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 1 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.expression <{is_soft = false, node_id = 4 : i64}> {
            talos.sv.expression.binary_op <{node_id = 5 : i64, operator_kind = 9 : i32, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 6 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !bits}> {}
              talos.sv.expression.integer_literal <{constant_value = "4'd0", node_id = 7 : i64, semantic_type = !bits}> {}
            }
          } loc("state.sv":8:9)
        }
      }
    }
    simulation.return
  }

  // CHECK-LABEL: simulation.func private @dynamic_array(
  // CHECK: %[[KNOWN:.*]] = simulation.logic.compare case_eq
  // CHECK: arith.andi %{{.*}}, %[[KNOWN]]
  // CHECK-NOT: compare case_eq
  // CHECK: simulation.error
  // CHECK: state.sv:9:9: error: constraint state contains X or Z
  // CHECK-NOT: simulation.error
  // CHECK: simulation.return
  simulation.func private @dynamic_array(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.ref<!simulation.dynamic_array<!s_nibble>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 8 : i64})
      <{code_unit_id = 9 : i64, entry_kind = 1 : i32}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.v", argument = 1, kind = direct, copyOut = false>]} {
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {simulation.constraint_mode_static_storages = array<i64>, simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [], simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [], simulation.random_properties = [], simulation.random_recursive_alias_guards = [], simulation.random_total_width = 0 : i64, simulation.randomize, simulation.randomize_explicit_properties, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 1 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.expression <{is_soft = false, node_id = 4 : i64}> {
            talos.sv.expression.inside <{item_count = 1 : i64, node_id = 5 : i64, semantic_type = !logic}> {
              talos.sv.expression.integer_literal <{constant_value = "4'b1", node_id = 7 : i64, semantic_type = !nibble}> {}
              talos.sv.expression.named_value <{node_id = 6 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !talos.dynarray<!nibble>}> {}
            }
          } loc("state.sv":9:9)
        }
      }
    }
    simulation.return
  }

  // CHECK-LABEL: simulation.func private @queue(
  // CHECK: %[[KNOWN:.*]] = simulation.logic.compare case_eq
  // CHECK: arith.andi %{{.*}}, %[[KNOWN]]
  // CHECK-NOT: compare case_eq
  // CHECK: simulation.error
  // CHECK: state.sv:10:9: error: constraint state contains X or Z
  // CHECK-NOT: simulation.error
  // CHECK: simulation.return
  simulation.func private @queue(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.ref<!simulation.queue<!s_nibble, 0>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 9 : i64})
      <{code_unit_id = 10 : i64, entry_kind = 1 : i32}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.v", argument = 1, kind = direct, copyOut = false>]} {
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {simulation.constraint_mode_static_storages = array<i64>, simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [], simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [], simulation.random_properties = [], simulation.random_recursive_alias_guards = [], simulation.random_total_width = 0 : i64, simulation.randomize, simulation.randomize_explicit_properties, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 1 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.expression <{is_soft = false, node_id = 4 : i64}> {
            talos.sv.expression.inside <{item_count = 1 : i64, node_id = 5 : i64, semantic_type = !logic}> {
              talos.sv.expression.integer_literal <{constant_value = "4'b1", node_id = 7 : i64, semantic_type = !nibble}> {}
              talos.sv.expression.named_value <{node_id = 6 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !talos.queue<!nibble, 0>}> {}
            }
          } loc("state.sv":10:9)
        }
      }
    }
    simulation.return
  }

  // CHECK-LABEL: simulation.func private @associative_array(
  // CHECK: %[[KNOWN:.*]] = simulation.logic.compare case_eq
  // CHECK: arith.andi %{{.*}}, %[[KNOWN]]
  // CHECK-NOT: compare case_eq
  // CHECK: simulation.error
  // CHECK: state.sv:11:9: error: constraint state contains X or Z
  // CHECK-NOT: simulation.error
  // CHECK: simulation.return
  simulation.func private @associative_array(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.ref<!simulation.assoc_array<i32, !s_nibble, true, false>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 10 : i64})
      <{code_unit_id = 11 : i64, entry_kind = 1 : i32}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.v", argument = 1, kind = direct, copyOut = false>]} {
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {simulation.constraint_mode_static_storages = array<i64>, simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [], simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [], simulation.random_properties = [], simulation.random_recursive_alias_guards = [], simulation.random_total_width = 0 : i64, simulation.randomize, simulation.randomize_explicit_properties, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 1 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.expression <{is_soft = false, node_id = 4 : i64}> {
            talos.sv.expression.inside <{item_count = 1 : i64, node_id = 5 : i64, semantic_type = !logic}> {
              talos.sv.expression.integer_literal <{constant_value = "4'b1", node_id = 7 : i64, semantic_type = !nibble}> {}
              talos.sv.expression.named_value <{node_id = 6 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !talos.assoc<!int, !nibble, false>}> {}
            }
          } loc("state.sv":11:9)
        }
      }
    }
    simulation.return
  }

  // CHECK-LABEL: simulation.func private @two_state_queue(
  // CHECK-NOT: compare case_eq
  // CHECK-NOT: simulation.error
  // CHECK: simulation.return
  simulation.func private @two_state_queue(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.ref<!simulation.queue<!s_bits, 0>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 11 : i64})
      <{code_unit_id = 12 : i64, entry_kind = 1 : i32}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.v", argument = 1, kind = direct, copyOut = false>]} {
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {simulation.constraint_mode_static_storages = array<i64>, simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [], simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [], simulation.random_properties = [], simulation.random_recursive_alias_guards = [], simulation.random_total_width = 0 : i64, simulation.randomize, simulation.randomize_explicit_properties, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 1 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.expression <{is_soft = false, node_id = 4 : i64}> {
            talos.sv.expression.inside <{item_count = 1 : i64, node_id = 5 : i64, semantic_type = !bit}> {
              talos.sv.expression.integer_literal <{constant_value = "4'b1", node_id = 7 : i64, semantic_type = !bits}> {}
              talos.sv.expression.named_value <{node_id = 6 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !talos.queue<!bits, 0>}> {}
            }
          } loc("state.sv":12:9)
        }
      }
    }
    simulation.return
  }

  // CHECK-LABEL: simulation.func private @unpacked_array(
  // CHECK: %[[KNOWN:.*]] = simulation.logic.compare case_eq
  // CHECK-NOT: compare case_eq
  // CHECK: simulation.error
  // CHECK: state.sv:13:9: error: constraint state contains X or Z
  // CHECK-NOT: simulation.error
  // CHECK: simulation.return
  simulation.func private @unpacked_array(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.ref<!simulation.unpacked_array<0 : 1 x !s_nibble>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 12 : i64})
      <{code_unit_id = 13 : i64, entry_kind = 1 : i32}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.v", argument = 1, kind = direct, copyOut = false>]} {
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {simulation.constraint_mode_static_storages = array<i64>, simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [], simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [], simulation.random_properties = [], simulation.random_recursive_alias_guards = [], simulation.random_total_width = 0 : i64, simulation.randomize, simulation.randomize_explicit_properties, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 1 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.expression <{is_soft = false, node_id = 4 : i64}> {
            talos.sv.expression.binary_op <{node_id = 5 : i64, operator_kind = 9 : i32, semantic_type = !logic}> {
              talos.sv.expression.named_value <{node_id = 6 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !nibble>}> {}
              talos.sv.expression.named_value <{node_id = 6 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !nibble>}> {}
            }
          } loc("state.sv":13:9)
        }
      }
    }
    simulation.return
  }

  // CHECK-LABEL: simulation.func private @set_member(
  // CHECK: %[[KNOWN:.*]] = simulation.logic.compare case_eq
  // CHECK-NOT: compare case_eq
  // CHECK: simulation.error
  // CHECK: state.sv:14:9: error: constraint state contains X or Z
  // CHECK-NOT: simulation.error
  // CHECK: simulation.return
  simulation.func private @set_member(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.ref<!s_nibble> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 13 : i64})
      <{code_unit_id = 14 : i64, entry_kind = 1 : i32}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.v", argument = 1, kind = direct, copyOut = false>]} {
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {simulation.constraint_mode_static_storages = array<i64>, simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [], simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [], simulation.random_properties = [], simulation.random_recursive_alias_guards = [], simulation.random_total_width = 0 : i64, simulation.randomize, simulation.randomize_explicit_properties, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 1 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.expression <{is_soft = false, node_id = 4 : i64}> {
            talos.sv.expression.inside <{item_count = 1 : i64, node_id = 5 : i64, semantic_type = !logic}> {
              talos.sv.expression.integer_literal <{constant_value = "4'b1", node_id = 7 : i64, semantic_type = !nibble}> {}
              talos.sv.expression.named_value <{node_id = 6 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !nibble}> {}
            }
          } loc("state.sv":14:9)
        }
      }
    }
    simulation.return
  }

  // CHECK-LABEL: simulation.func private @set_bound(
  // CHECK: %[[KNOWN:.*]] = simulation.logic.compare case_eq
  // CHECK-NOT: compare case_eq
  // CHECK: simulation.error
  // CHECK: state.sv:15:9: error: constraint state contains X or Z
  // CHECK-NOT: simulation.error
  // CHECK: simulation.return
  simulation.func private @set_bound(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.ref<!s_nibble> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 14 : i64})
      <{code_unit_id = 15 : i64, entry_kind = 1 : i32}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.v", argument = 1, kind = direct, copyOut = false>]} {
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {simulation.constraint_mode_static_storages = array<i64>, simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [], simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [], simulation.random_properties = [], simulation.random_recursive_alias_guards = [], simulation.random_total_width = 0 : i64, simulation.randomize, simulation.randomize_explicit_properties, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 1 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.expression <{is_soft = false, node_id = 4 : i64}> {
            talos.sv.expression.inside <{item_count = 1 : i64, node_id = 5 : i64, semantic_type = !logic}> {
              talos.sv.expression.integer_literal <{constant_value = "4'b1", node_id = 7 : i64, semantic_type = !nibble}> {}
              talos.sv.expression.value_range <{node_id = 8 : i64, range_kind = 0 : i32, semantic_type = !talos.void}> {
                talos.sv.expression.named_value <{node_id = 6 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !nibble}> {}
                talos.sv.expression.integer_literal <{constant_value = "4'd5", node_id = 7 : i64, semantic_type = !nibble}> {}
              }
            }
          } loc("state.sv":15:9)
        }
      }
    }
    simulation.return
  }

  // CHECK-LABEL: simulation.func private @implication(
  // CHECK: %[[KNOWN:.*]] = simulation.logic.compare case_eq
  // CHECK-NOT: compare case_eq
  // CHECK: simulation.error
  // CHECK: state.sv:16:9: error: constraint state contains X or Z
  // CHECK-NOT: simulation.error
  // CHECK: simulation.return
  simulation.func private @implication(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.ref<!s_nibble> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 15 : i64})
      <{code_unit_id = 16 : i64, entry_kind = 1 : i32}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.v", argument = 1, kind = direct, copyOut = false>]} {
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {simulation.constraint_mode_static_storages = array<i64>, simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [], simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [], simulation.random_properties = [], simulation.random_recursive_alias_guards = [], simulation.random_total_width = 0 : i64, simulation.randomize, simulation.randomize_explicit_properties, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 1 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.implication <{node_id = 4 : i64}> {
            talos.sv.expression.binary_op <{node_id = 5 : i64, operator_kind = 9 : i32, semantic_type = !logic}> {
              talos.sv.expression.named_value <{node_id = 6 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !nibble}> {}
              talos.sv.expression.integer_literal <{constant_value = "4'd0", node_id = 7 : i64, semantic_type = !nibble}> {}
            }
            talos.sv.constraint.expression <{is_soft = false, node_id = 4 : i64}> {
              talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 7 : i64, semantic_type = !bit}> {}
            }
          } loc("state.sv":16:9)
        }
      }
    }
    simulation.return
  }

  // CHECK-LABEL: simulation.func private @condition(
  // CHECK: %[[KNOWN:.*]] = simulation.logic.compare case_eq
  // CHECK-NOT: compare case_eq
  // CHECK: simulation.error
  // CHECK: state.sv:17:9: error: constraint state contains X or Z
  // CHECK-NOT: simulation.error
  // CHECK: simulation.return
  simulation.func private @condition(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.ref<!s_nibble> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 16 : i64})
      <{code_unit_id = 17 : i64, entry_kind = 1 : i32}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.v", argument = 1, kind = direct, copyOut = false>]} {
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {simulation.constraint_mode_static_storages = array<i64>, simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [], simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [], simulation.random_properties = [], simulation.random_recursive_alias_guards = [], simulation.random_total_width = 0 : i64, simulation.randomize, simulation.randomize_explicit_properties, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 1 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.conditional <{has_else = false, node_id = 4 : i64}> {
            talos.sv.expression.binary_op <{node_id = 5 : i64, operator_kind = 9 : i32, semantic_type = !logic}> {
              talos.sv.expression.named_value <{node_id = 6 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !nibble}> {}
              talos.sv.expression.integer_literal <{constant_value = "4'd0", node_id = 7 : i64, semantic_type = !nibble}> {}
            }
            talos.sv.constraint.expression <{is_soft = false, node_id = 4 : i64}> {
              talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 7 : i64, semantic_type = !bit}> {}
            }
          } loc("state.sv":17:9)
        }
      }
    }
    simulation.return
  }

  // CHECK-LABEL: simulation.func private @operator(
  // CHECK: %[[KNOWN:.*]] = simulation.logic.compare case_eq
  // CHECK-NOT: compare case_eq
  // CHECK: simulation.error
  // CHECK: state.sv:18:9: error: constraint state contains X or Z
  // CHECK-NOT: simulation.error
  // CHECK: simulation.return
  simulation.func private @operator(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.ref<!s_nibble> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 17 : i64})
      <{code_unit_id = 18 : i64, entry_kind = 1 : i32}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.v", argument = 1, kind = direct, copyOut = false>]} {
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {simulation.constraint_mode_static_storages = array<i64>, simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [], simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [], simulation.random_properties = [], simulation.random_recursive_alias_guards = [], simulation.random_total_width = 0 : i64, simulation.randomize, simulation.randomize_explicit_properties, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 1 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.expression <{is_soft = false, node_id = 4 : i64}> {
            talos.sv.expression.unary_op <{node_id = 5 : i64, operator_kind = 2 : i32, semantic_type = !nibble}> {
              talos.sv.expression.named_value <{node_id = 6 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !nibble}> {}
            }
          } loc("state.sv":18:9)
        }
      }
    }
    simulation.return
  }

  // CHECK-LABEL: simulation.func private @selection(
  // CHECK: %[[KNOWN:.*]] = simulation.logic.compare case_eq
  // CHECK-NOT: compare case_eq
  // CHECK: simulation.error
  // CHECK: state.sv:19:9: error: constraint state contains X or Z
  // CHECK-NOT: simulation.error
  // CHECK: simulation.return
  simulation.func private @selection(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.ref<!s_nibble> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 18 : i64})
      <{code_unit_id = 19 : i64, entry_kind = 1 : i32}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.v", argument = 1, kind = direct, copyOut = false>]} {
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {simulation.constraint_mode_static_storages = array<i64>, simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [], simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [], simulation.random_properties = [], simulation.random_recursive_alias_guards = [], simulation.random_total_width = 0 : i64, simulation.randomize, simulation.randomize_explicit_properties, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 1 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.expression <{is_soft = false, node_id = 4 : i64}> {
            talos.sv.expression.binary_op <{node_id = 5 : i64, operator_kind = 9 : i32, semantic_type = !logic}> {
              talos.sv.expression.element_select <{node_id = 8 : i64, semantic_type = !logic}> {
                talos.sv.expression.named_value <{node_id = 6 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !nibble}> {}
                talos.sv.expression.integer_literal <{constant_value = "1", node_id = 7 : i64, semantic_type = !int}> {}
              }
              talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 7 : i64, semantic_type = !logic}> {}
            }
          } loc("state.sv":19:9)
        }
      }
    }
    simulation.return
  }

  // CHECK-LABEL: simulation.func private @conversion(
  // CHECK-NOT: compare case_eq
  // CHECK-NOT: simulation.error
  // CHECK: simulation.return
  simulation.func private @conversion(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.ref<!s_nibble> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 19 : i64})
      <{code_unit_id = 20 : i64, entry_kind = 1 : i32}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.v", argument = 1, kind = direct, copyOut = false>]} {
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {simulation.constraint_mode_static_storages = array<i64>, simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [], simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [], simulation.random_properties = [], simulation.random_recursive_alias_guards = [], simulation.random_total_width = 0 : i64, simulation.randomize, simulation.randomize_explicit_properties, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 1 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.expression <{is_soft = false, node_id = 4 : i64}> {
            talos.sv.expression.binary_op <{node_id = 5 : i64, operator_kind = 9 : i32, semantic_type = !bit}> {
              talos.sv.expression.conversion <{node_id = 9 : i64, semantic_type = !bits}> {
                talos.sv.expression.named_value <{node_id = 6 : i64, referenced_path = "top.v", referenced_symbol = @v, semantic_type = !nibble}> {}
              }
              talos.sv.expression.integer_literal <{constant_value = "4'd0", node_id = 7 : i64, semantic_type = !bits}> {}
            }
          } loc("state.sv":20:9)
        }
      }
    }
    simulation.return
  }
}
