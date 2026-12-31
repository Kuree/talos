// RUN: talos-opt %s --pass-pipeline='builtin.module(talos-sim-prepare-unit-lowering,simulation.design(simulation.func(talos-sim-lower-unit,cse)))' | FileCheck %s

// IEEE 1800-2023 18.3, 18.5.12. Each kind of four-state value that a constraint
// reads, and each kind of reader, checks its x and z bits once with one error
// per source place. Two-state values and values converted to two states need no
// check.
!l1 = !talos.integral<1, false, true, 0 : 0, logic>
!b1 = !talos.integral<1, false, false, 0 : 0, bit>
!i32 = !talos.integral<32, true, false, 31 : 0, int>
!l4 = !talos.ranged_packed_array<3 : 0 x !l1>
!b4 = !talos.ranged_packed_array<3 : 0 x !b1>
!l70 = !talos.ranged_packed_array<69 : 0 x !l1>
!mat = !talos.ranged_packed_array<1 : 0 x !l4>
!l2 = !talos.ranged_packed_array<1 : 0 x !l1>
!b2 = !talos.ranged_packed_array<1 : 0 x !b1>
!ps = !talos.source_aggregate<"top", true, false, false, false, true, false, 4, 4, 4, 0, [{name = "hi", ordinal = 0 : i32, packed_offset = 2 : i64, type = !l2}, {name = "lo", ordinal = 1 : i32, packed_offset = 0 : i64, type = !b2}]>
!pu = !talos.source_aggregate<"top", true, true, false, false, true, false, 4, 4, 4, 0, [{name = "whole", ordinal = 0 : i32, packed_offset = 0 : i64, type = !l4}, {name = "parts", ordinal = 1 : i32, packed_offset = 0 : i64, type = !ps}]>
!us = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 8, 8, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, type = !l4}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !b4}]>
!sl4 = !simulation.packed_array<3 : 0 x !simulation.logic<1>>
!sb4 = !simulation.packed_array<3 : 0 x i1>
!sps = !simulation.packed_struct<[#simulation.field<name = "hi", type = !simulation.packed_array<1 : 0 x !simulation.logic<1>>, ordinal = 0, packedOffset = 2>, #simulation.field<name = "lo", type = !simulation.packed_array<1 : 0 x i1>, ordinal = 1, packedOffset = 0>]>
!spu = !simulation.packed_union<fields = [#simulation.field<name = "whole", type = !sl4, ordinal = 0, packedOffset = 0>, #simulation.field<name = "parts", type = !sps, ordinal = 1, packedOffset = 0>], isTagged = false>
!sus = !simulation.unpacked_struct<[#simulation.field<name = "a", type = !sl4, ordinal = 0, packedOffset = 0>, #simulation.field<name = "b", type = !sb4, ordinal = 1, packedOffset = 0>]>

simulation.design @types {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : !sl4 design hierarchy "t.v0"
  simulation.storage.decl 1 in 0 : !simulation.packed_array<69 : 0 x !simulation.logic<1>> design hierarchy "t.v1"
  simulation.storage.decl 2 in 0 : !simulation.packed_array<1 : 0 x !sl4> design hierarchy "t.v2"
  simulation.storage.decl 3 in 0 : !sps design hierarchy "t.v3"
  simulation.storage.decl 4 in 0 : !spu design hierarchy "t.v4"
  simulation.storage.decl 5 in 0 : !sus design hierarchy "t.v5"
  simulation.storage.decl 6 in 0 : !simulation.dynamic_array<!sl4> design hierarchy "t.v6"
  simulation.storage.decl 7 in 0 : !simulation.queue<!sl4, 0> design hierarchy "t.v7"
  simulation.storage.decl 8 in 0 : !simulation.assoc_array<i32, !sl4, true, false> design hierarchy "t.v8"
  simulation.storage.decl 9 in 0 : !simulation.unpacked_array<0 : 1 x !sl4> design hierarchy "t.v9"
  simulation.storage.decl 10 in 0 : !sb4 design hierarchy "t.b0"
  simulation.storage.decl 11 in 0 : !simulation.queue<!sb4, 0> design hierarchy "t.bq"
  simulation.code_unit.decl 1 in 0 initial hierarchy "values"
  simulation.code_unit.decl 2 in 0 initial hierarchy "readers"
  simulation.code_unit.decl 3 in 0 initial hierarchy "clean"

  // Four-state value kinds: packed <=64b, wide >64b, 2D packed matrix, packed
  // struct, packed union, unpacked struct 4-state field, dynamic array, queue,
  // associative array, and unpacked array.
  // CHECK-LABEL: simulation.func private @values(
  // CHECK: simulation.logic.compare case_eq {{.*}}!simulation.logic<4>
  // CHECK: simulation.logic.compare case_eq {{.*}}!simulation.logic<70>
  // CHECK: simulation.logic.compare case_eq {{.*}}!simulation.logic<8>
  // CHECK-COUNT-3: simulation.logic.compare case_eq {{.*}}!simulation.logic<4>
  // CHECK: %[[D:.*]] = simulation.logic.compare case_eq
  // CHECK: arith.andi %{{.*}}, %[[D]]
  // CHECK: %[[Q:.*]] = simulation.logic.compare case_eq
  // CHECK: arith.andi %{{.*}}, %[[Q]]
  // CHECK: %[[A:.*]] = simulation.logic.compare case_eq
  // CHECK: arith.andi %{{.*}}, %[[A]]
  // CHECK: simulation.logic.compare case_eq {{.*}}!simulation.logic<8>
  // CHECK-NOT: compare case_eq
  // CHECK: simulation.error
  // CHECK: state.sv:1:9: error: constraint state contains X or Z
  // CHECK: state.sv:2:9: error: constraint state contains X or Z
  // CHECK: state.sv:3:9: error: constraint state contains X or Z
  // CHECK: state.sv:4:9: error: constraint state contains X or Z
  // CHECK: state.sv:5:9: error: constraint state contains X or Z
  // CHECK: state.sv:6:9: error: constraint state contains X or Z
  // CHECK: state.sv:7:9: error: constraint state contains X or Z
  // CHECK: state.sv:8:9: error: constraint state contains X or Z
  // CHECK: state.sv:9:9: error: constraint state contains X or Z
  // CHECK: simulation.error
  // CHECK: state.sv:10:9: error: constraint state contains X or Z
  // CHECK-NOT: simulation.error
  // CHECK: simulation.return
  simulation.func private @values(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v0: !simulation.ref<!sl4> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %v1: !simulation.ref<!simulation.packed_array<69 : 0 x !simulation.logic<1>>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %v2: !simulation.ref<!simulation.packed_array<1 : 0 x !sl4>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %v3: !simulation.ref<!sps> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}, %v4: !simulation.ref<!spu> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64}, %v5: !simulation.ref<!sus> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 5 : i64}, %v6: !simulation.ref<!simulation.dynamic_array<!sl4>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 6 : i64}, %v7: !simulation.ref<!simulation.queue<!sl4, 0>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 7 : i64}, %v8: !simulation.ref<!simulation.assoc_array<i32, !sl4, true, false>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 8 : i64}, %v9: !simulation.ref<!simulation.unpacked_array<0 : 1 x !sl4>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 9 : i64})
      <{code_unit_id = 1 : i64, entry_kind = 1 : i32}> attributes {simulation.bindings = [#simulation.argument_binding<path = "t.v0", argument = 1, kind = direct, copyOut = false>, #simulation.argument_binding<path = "t.v1", argument = 2, kind = direct, copyOut = false>, #simulation.argument_binding<path = "t.v2", argument = 3, kind = direct, copyOut = false>, #simulation.argument_binding<path = "t.v3", argument = 4, kind = direct, copyOut = false>, #simulation.argument_binding<path = "t.v4", argument = 5, kind = direct, copyOut = false>, #simulation.argument_binding<path = "t.v5", argument = 6, kind = direct, copyOut = false>, #simulation.argument_binding<path = "t.v6", argument = 7, kind = direct, copyOut = false>, #simulation.argument_binding<path = "t.v7", argument = 8, kind = direct, copyOut = false>, #simulation.argument_binding<path = "t.v8", argument = 9, kind = direct, copyOut = false>, #simulation.argument_binding<path = "t.v9", argument = 10, kind = direct, copyOut = false>]} {
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !i32, subroutine_kind = 0 : i32}> attributes {simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [], simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [], simulation.random_properties = [], simulation.random_recursive_alias_guards = [], simulation.random_total_width = 0 : i64, simulation.randomize, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 10 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.expression <{is_soft = false, node_id = 4 : i64}> { talos.sv.expression.binary_op <{node_id = 5 : i64, operator_kind = 9 : i32, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 6 : i64, referenced_path = "t.v0", referenced_symbol = @v0, semantic_type = !l4}> {} talos.sv.expression.integer_literal <{constant_value = "4'd0", node_id = 7 : i64, semantic_type = !l4}> {} } } loc("state.sv":1:9)
          talos.sv.constraint.expression <{is_soft = false, node_id = 8 : i64}> { talos.sv.expression.binary_op <{node_id = 9 : i64, operator_kind = 9 : i32, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "t.v1", referenced_symbol = @v1, semantic_type = !l70}> {} talos.sv.expression.integer_literal <{constant_value = "70'd0", node_id = 11 : i64, semantic_type = !l70}> {} } } loc("state.sv":2:9)
          talos.sv.constraint.expression <{is_soft = false, node_id = 12 : i64}> { talos.sv.expression.binary_op <{node_id = 13 : i64, operator_kind = 9 : i32, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "t.v2", referenced_symbol = @v2, semantic_type = !mat}> {} talos.sv.expression.integer_literal <{constant_value = "8'd0", node_id = 15 : i64, semantic_type = !mat}> {} } } loc("state.sv":3:9)
          talos.sv.constraint.expression <{is_soft = false, node_id = 16 : i64}> { talos.sv.expression.binary_op <{node_id = 17 : i64, operator_kind = 9 : i32, semantic_type = !l1}> { talos.sv.expression.conversion <{node_id = 18 : i64, semantic_type = !l4}> { talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "t.v3", referenced_symbol = @v3, semantic_type = !ps}> {} } talos.sv.expression.integer_literal <{constant_value = "4'd0", node_id = 20 : i64, semantic_type = !l4}> {} } } loc("state.sv":4:9)
          talos.sv.constraint.expression <{is_soft = false, node_id = 21 : i64}> { talos.sv.expression.binary_op <{node_id = 22 : i64, operator_kind = 9 : i32, semantic_type = !l1}> { talos.sv.expression.conversion <{node_id = 23 : i64, semantic_type = !l4}> { talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "t.v4", referenced_symbol = @v4, semantic_type = !pu}> {} } talos.sv.expression.integer_literal <{constant_value = "4'd0", node_id = 25 : i64, semantic_type = !l4}> {} } } loc("state.sv":5:9)
          talos.sv.constraint.expression <{is_soft = false, node_id = 26 : i64}> { talos.sv.expression.binary_op <{node_id = 27 : i64, operator_kind = 9 : i32, semantic_type = !l1}> { talos.sv.expression.member_access <{node_id = 28 : i64, referenced_path = "t.a", referenced_symbol = @a, semantic_type = !l4}> attributes {field_ordinal = 0 : i64} { talos.sv.expression.named_value <{node_id = 29 : i64, referenced_path = "t.v5", referenced_symbol = @v5, semantic_type = !us}> {} } talos.sv.expression.integer_literal <{constant_value = "4'd0", node_id = 30 : i64, semantic_type = !l4}> {} } } loc("state.sv":6:9)
          talos.sv.constraint.expression <{is_soft = false, node_id = 31 : i64}> { talos.sv.expression.inside <{item_count = 1 : i64, node_id = 32 : i64, semantic_type = !l1}> { talos.sv.expression.integer_literal <{constant_value = "4'b1", node_id = 33 : i64, semantic_type = !l4}> {} talos.sv.expression.named_value <{node_id = 34 : i64, referenced_path = "t.v6", referenced_symbol = @v6, semantic_type = !talos.dynarray<!l4>}> {} } } loc("state.sv":7:9)
          talos.sv.constraint.expression <{is_soft = false, node_id = 35 : i64}> { talos.sv.expression.inside <{item_count = 1 : i64, node_id = 36 : i64, semantic_type = !l1}> { talos.sv.expression.integer_literal <{constant_value = "4'b1", node_id = 37 : i64, semantic_type = !l4}> {} talos.sv.expression.named_value <{node_id = 38 : i64, referenced_path = "t.v7", referenced_symbol = @v7, semantic_type = !talos.queue<!l4, 0>}> {} } } loc("state.sv":8:9)
          talos.sv.constraint.expression <{is_soft = false, node_id = 39 : i64}> { talos.sv.expression.inside <{item_count = 1 : i64, node_id = 40 : i64, semantic_type = !l1}> { talos.sv.expression.integer_literal <{constant_value = "4'b1", node_id = 41 : i64, semantic_type = !l4}> {} talos.sv.expression.named_value <{node_id = 42 : i64, referenced_path = "t.v8", referenced_symbol = @v8, semantic_type = !talos.assoc<!i32, !l4, false>}> {} } } loc("state.sv":9:9)
          talos.sv.constraint.expression <{is_soft = false, node_id = 43 : i64}> { talos.sv.expression.binary_op <{node_id = 44 : i64, operator_kind = 9 : i32, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 45 : i64, referenced_path = "t.v9", referenced_symbol = @v9, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !l4>}> {} talos.sv.expression.named_value <{node_id = 46 : i64, referenced_path = "t.v9", referenced_symbol = @v9, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !l4>}> {} } } loc("state.sv":10:9)
        }
      }
    }
    simulation.return
  }

  // Reader forms: set member, set range bound, implication guard, conditional
  // guard, unary operator, and element selection.
  // CHECK-LABEL: simulation.func private @readers(
  // CHECK-COUNT-2: simulation.logic.compare case_eq
  // CHECK-NOT: compare case_eq
  // CHECK: simulation.error
  // CHECK: state.sv:11:9: error: constraint state contains X or Z
  // CHECK: state.sv:12:9: error: constraint state contains X or Z
  // CHECK: state.sv:13:9: error: constraint state contains X or Z
  // CHECK: state.sv:14:9: error: constraint state contains X or Z
  // CHECK: state.sv:15:9: error: constraint state contains X or Z
  // CHECK: simulation.error
  // CHECK: state.sv:16:9: error: constraint state contains X or Z
  // CHECK-NOT: simulation.error
  // CHECK: simulation.return
  simulation.func private @readers(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v0: !simulation.ref<!sl4> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
      <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> attributes {simulation.bindings = [#simulation.argument_binding<path = "t.v0", argument = 1, kind = direct, copyOut = false>]} {
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !i32, subroutine_kind = 0 : i32}> attributes {simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [], simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [], simulation.random_properties = [], simulation.random_recursive_alias_guards = [], simulation.random_total_width = 0 : i64, simulation.randomize, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 6 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.expression <{is_soft = false, node_id = 4 : i64}> { talos.sv.expression.inside <{item_count = 1 : i64, node_id = 5 : i64, semantic_type = !l1}> { talos.sv.expression.integer_literal <{constant_value = "4'b1", node_id = 6 : i64, semantic_type = !l4}> {} talos.sv.expression.named_value <{node_id = 7 : i64, referenced_path = "t.v0", referenced_symbol = @v0, semantic_type = !l4}> {} } } loc("state.sv":11:9)
          talos.sv.constraint.expression <{is_soft = false, node_id = 8 : i64}> { talos.sv.expression.inside <{item_count = 1 : i64, node_id = 9 : i64, semantic_type = !l1}> { talos.sv.expression.integer_literal <{constant_value = "4'b1", node_id = 10 : i64, semantic_type = !l4}> {} talos.sv.expression.value_range <{node_id = 11 : i64, range_kind = 0 : i32, semantic_type = !talos.void}> { talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "t.v0", referenced_symbol = @v0, semantic_type = !l4}> {} talos.sv.expression.integer_literal <{constant_value = "4'd5", node_id = 13 : i64, semantic_type = !l4}> {} } } } loc("state.sv":12:9)
          talos.sv.constraint.implication <{node_id = 14 : i64}> { talos.sv.expression.binary_op <{node_id = 15 : i64, operator_kind = 9 : i32, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "t.v0", referenced_symbol = @v0, semantic_type = !l4}> {} talos.sv.expression.integer_literal <{constant_value = "4'd0", node_id = 17 : i64, semantic_type = !l4}> {} } talos.sv.constraint.expression <{is_soft = false, node_id = 18 : i64}> { talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 19 : i64, semantic_type = !b1}> {} } } loc("state.sv":13:9)
          talos.sv.constraint.conditional <{has_else = false, node_id = 20 : i64}> { talos.sv.expression.binary_op <{node_id = 21 : i64, operator_kind = 9 : i32, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "t.v0", referenced_symbol = @v0, semantic_type = !l4}> {} talos.sv.expression.integer_literal <{constant_value = "4'd0", node_id = 23 : i64, semantic_type = !l4}> {} } talos.sv.constraint.expression <{is_soft = false, node_id = 24 : i64}> { talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 25 : i64, semantic_type = !b1}> {} } } loc("state.sv":14:9)
          talos.sv.constraint.expression <{is_soft = false, node_id = 26 : i64}> { talos.sv.expression.unary_op <{node_id = 27 : i64, operator_kind = 2 : i32, semantic_type = !l4}> { talos.sv.expression.named_value <{node_id = 28 : i64, referenced_path = "t.v0", referenced_symbol = @v0, semantic_type = !l4}> {} } } loc("state.sv":15:9)
          talos.sv.constraint.expression <{is_soft = false, node_id = 29 : i64}> { talos.sv.expression.binary_op <{node_id = 30 : i64, operator_kind = 9 : i32, semantic_type = !l1}> { talos.sv.expression.element_select <{node_id = 31 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 32 : i64, referenced_path = "t.v0", referenced_symbol = @v0, semantic_type = !l4}> {} talos.sv.expression.integer_literal <{constant_value = "1", node_id = 33 : i64, semantic_type = !i32}> {} } talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 34 : i64, semantic_type = !l1}> {} } } loc("state.sv":16:9)
        }
      }
    }
    simulation.return
  }

  // Negative cases: 2-state field of mixed struct, 2-state packed value,
  // 2-state queue, and 4-state value converted to 2-state need no check.
  // CHECK-LABEL: simulation.func private @clean(
  // CHECK-NOT: compare case_eq
  // CHECK-NOT: simulation.error
  // CHECK: simulation.return
  simulation.func private @clean(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v5: !simulation.ref<!sus> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 5 : i64}, %b0: !simulation.ref<!sb4> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 10 : i64}, %bq: !simulation.ref<!simulation.queue<!sb4, 0>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 11 : i64}, %v0: !simulation.ref<!sl4> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
      <{code_unit_id = 3 : i64, entry_kind = 1 : i32}> attributes {simulation.bindings = [#simulation.argument_binding<path = "t.v5", argument = 1, kind = direct, copyOut = false>, #simulation.argument_binding<path = "t.b0", argument = 2, kind = direct, copyOut = false>, #simulation.argument_binding<path = "t.bq", argument = 3, kind = direct, copyOut = false>, #simulation.argument_binding<path = "t.v0", argument = 4, kind = direct, copyOut = false>]} {
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "randomize", constraint_restrictions = [], has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 2 : i64, semantic_type = !i32, subroutine_kind = 0 : i32}> attributes {simulation.random_constraint_count = 0 : i32, simulation.random_container_properties = [], simulation.random_nested_constraint_modes = [], simulation.random_nested_hooks = [], simulation.random_properties = [], simulation.random_recursive_alias_guards = [], simulation.random_total_width = 0 : i64, simulation.randomize, simulation.randomize_scope} {
        talos.sv.constraint.list <{item_count = 4 : i64, node_id = 3 : i64}> {
          talos.sv.constraint.expression <{is_soft = false, node_id = 4 : i64}> { talos.sv.expression.binary_op <{node_id = 5 : i64, operator_kind = 9 : i32, semantic_type = !b1}> { talos.sv.expression.member_access <{node_id = 6 : i64, referenced_path = "t.b", referenced_symbol = @b, semantic_type = !b4}> attributes {field_ordinal = 1 : i64} { talos.sv.expression.named_value <{node_id = 7 : i64, referenced_path = "t.v5", referenced_symbol = @v5, semantic_type = !us}> {} } talos.sv.expression.integer_literal <{constant_value = "4'd0", node_id = 8 : i64, semantic_type = !b4}> {} } } loc("state.sv":17:9)
          talos.sv.constraint.expression <{is_soft = false, node_id = 9 : i64}> { talos.sv.expression.binary_op <{node_id = 10 : i64, operator_kind = 9 : i32, semantic_type = !b1}> { talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "t.b0", referenced_symbol = @b0, semantic_type = !b4}> {} talos.sv.expression.integer_literal <{constant_value = "4'd0", node_id = 12 : i64, semantic_type = !b4}> {} } } loc("state.sv":18:9)
          talos.sv.constraint.expression <{is_soft = false, node_id = 13 : i64}> { talos.sv.expression.inside <{item_count = 1 : i64, node_id = 14 : i64, semantic_type = !b1}> { talos.sv.expression.integer_literal <{constant_value = "4'b1", node_id = 15 : i64, semantic_type = !b4}> {} talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "t.bq", referenced_symbol = @bq, semantic_type = !talos.queue<!b4, 0>}> {} } } loc("state.sv":19:9)
          talos.sv.constraint.expression <{is_soft = false, node_id = 17 : i64}> { talos.sv.expression.binary_op <{node_id = 18 : i64, operator_kind = 9 : i32, semantic_type = !b1}> { talos.sv.expression.conversion <{node_id = 19 : i64, semantic_type = !b4}> { talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "t.v0", referenced_symbol = @v0, semantic_type = !l4}> {} } talos.sv.expression.integer_literal <{constant_value = "4'd0", node_id = 21 : i64, semantic_type = !b4}> {} } } loc("state.sv":20:9)
        }
      }
    }
    simulation.return
  }
}
