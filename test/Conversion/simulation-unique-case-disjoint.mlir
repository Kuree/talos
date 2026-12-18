// RUN: talos-opt %s --pass-pipeline='builtin.module(talos-sim-prepare-unit-lowering,simulation.design(simulation.func(talos-sim-lower-unit),talos-sim-merge-unit-outlines))' | FileCheck %s
// Exact constant item sets are disjoint even with X/Z. Duplicates within one
// item are legal. Wildcard selectors can match several distinct labels.
!logic2 = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>
!bit2 = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>
module {
  simulation.design @disjoint {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !simulation.packed_array<1 : 0 x !simulation.logic<1>> design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "disjoint"
    // CHECK-LABEL: simulation.design @disjoint
    simulation.func @disjoint(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %selector: !simulation.ref<!simulation.packed_array<1 : 0 x !simulation.logic<1>>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.selector", argument = 1, kind = direct, copyOut = false>]} {
      talos.sv.statement.case <{check_kind = 1 : i32, condition_kind = 0 : i32, has_default = true, item_count = 2 : i64, item_label_counts = array<i64: 1, 1>, node_id = 1 : i64}> {
        talos.sv.expression.named_value <{node_id = 2 : i64, referenced_path = "top.selector", referenced_symbol = @selector, semantic_type = !logic2}> {}
        talos.sv.expression.integer_literal <{constant_value = "2'b00", node_id = 3 : i64, semantic_type = !logic2}> {}
        talos.sv.expression.integer_literal <{constant_value = "2'b01", node_id = 4 : i64, semantic_type = !logic2}> {}
        talos.sv.statement.empty <{node_id = 5 : i64}> {}
        talos.sv.statement.empty <{node_id = 6 : i64}> {}
        talos.sv.statement.empty <{node_id = 7 : i64}> {}
      }
      simulation.return
    }
  }
// CHECK-NOT: simulation.display
// CHECK-NOT: multiple matches
  simulation.design @same_item {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !simulation.packed_array<1 : 0 x !simulation.logic<1>> design
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "same_item"
    // CHECK-LABEL: simulation.design @same_item
    simulation.func @same_item(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %selector: !simulation.ref<!simulation.packed_array<1 : 0 x !simulation.logic<1>>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.selector", argument = 1, kind = direct, copyOut = false>]} {
      talos.sv.statement.case <{check_kind = 1 : i32, condition_kind = 0 : i32, has_default = true, item_count = 2 : i64, item_label_counts = array<i64: 2, 1>, node_id = 1 : i64}> {
        talos.sv.expression.named_value <{node_id = 2 : i64, referenced_path = "top.selector", referenced_symbol = @selector, semantic_type = !logic2}> {}
        talos.sv.expression.integer_literal <{constant_value = "2'b00", node_id = 3 : i64, semantic_type = !logic2}> {}
        talos.sv.expression.integer_literal <{constant_value = "2'b00", node_id = 4 : i64, semantic_type = !logic2}> {}
        talos.sv.expression.integer_literal <{constant_value = "2'b01", node_id = 5 : i64, semantic_type = !logic2}> {}
        talos.sv.statement.empty <{node_id = 6 : i64}> {}
        talos.sv.statement.empty <{node_id = 7 : i64}> {}
        talos.sv.statement.empty <{node_id = 8 : i64}> {}
      }
      simulation.return
    }
  }
// CHECK-NOT: simulation.display
// CHECK-NOT: multiple matches
  simulation.design @overlap {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !simulation.packed_array<1 : 0 x !simulation.logic<1>> design
    simulation.code_unit.decl 3 in 0 always_comb hierarchy "overlap"
    // CHECK-LABEL: simulation.design @overlap
    simulation.func @overlap(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %selector: !simulation.ref<!simulation.packed_array<1 : 0 x !simulation.logic<1>>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 4 : i32, code_unit_id = 3 : i64}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.selector", argument = 1, kind = direct, copyOut = false>]} {
      talos.sv.statement.case <{check_kind = 1 : i32, condition_kind = 0 : i32, has_default = true, item_count = 2 : i64, item_label_counts = array<i64: 1, 1>, node_id = 1 : i64}> {
        talos.sv.expression.named_value <{node_id = 2 : i64, referenced_path = "top.selector", referenced_symbol = @selector, semantic_type = !logic2}> {}
        talos.sv.expression.integer_literal <{constant_value = "2'b00", node_id = 3 : i64, semantic_type = !logic2}> {}
        talos.sv.expression.integer_literal <{constant_value = "2'b00", node_id = 4 : i64, semantic_type = !logic2}> {}
        talos.sv.statement.empty <{node_id = 5 : i64}> {}
        talos.sv.statement.empty <{node_id = 6 : i64}> {}
        talos.sv.statement.empty <{node_id = 7 : i64}> {}
      }
      simulation.return
    }
  }
// CHECK: multiple matches
  // Labels the importer converted implicitly to the selector type, such as
  // `2'd1` against a `logic [1:0]` selector, are exact constants of that width.
  simulation.design @converted_labels {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !simulation.packed_array<1 : 0 x !simulation.logic<1>> design
    simulation.code_unit.decl 5 in 0 always_comb hierarchy "converted_labels"
    // CHECK-LABEL: simulation.design @converted_labels
    simulation.func @converted_labels(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %selector: !simulation.ref<!simulation.packed_array<1 : 0 x !simulation.logic<1>>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 4 : i32, code_unit_id = 5 : i64}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.selector", argument = 1, kind = direct, copyOut = false>]} {
      talos.sv.statement.case <{check_kind = 1 : i32, condition_kind = 0 : i32, has_default = true, item_count = 2 : i64, item_label_counts = array<i64: 1, 1>, node_id = 1 : i64}> {
        talos.sv.expression.named_value <{node_id = 2 : i64, referenced_path = "top.selector", referenced_symbol = @selector, semantic_type = !logic2}> {}
        talos.sv.expression.conversion <{node_id = 3 : i64, semantic_type = !logic2}> attributes {folded_constant = "2'b00", is_implicit = true, is_signed = false} {
          talos.sv.expression.integer_literal <{constant_value = "2'b00", node_id = 8 : i64, semantic_type = !bit2}> attributes {is_signed = false} {}
        }
        talos.sv.expression.conversion <{node_id = 4 : i64, semantic_type = !logic2}> attributes {folded_constant = "2'b01", is_implicit = true, is_signed = false} {
          talos.sv.expression.integer_literal <{constant_value = "2'b01", node_id = 9 : i64, semantic_type = !bit2}> attributes {is_signed = false} {}
        }
        talos.sv.statement.empty <{node_id = 5 : i64}> {}
        talos.sv.statement.empty <{node_id = 6 : i64}> {}
        talos.sv.statement.empty <{node_id = 7 : i64}> {}
      }
      simulation.return
    }
  }
// CHECK-NOT: simulation.display
// CHECK-NOT: multiple matches
  simulation.design @unknown_distinct {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !simulation.packed_array<1 : 0 x !simulation.logic<1>> design
    simulation.code_unit.decl 4 in 0 always_comb hierarchy "unknown_distinct"
    // CHECK-LABEL: simulation.design @unknown_distinct
    simulation.func @unknown_distinct(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %selector: !simulation.ref<!simulation.packed_array<1 : 0 x !simulation.logic<1>>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 4 : i32, code_unit_id = 4 : i64}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.selector", argument = 1, kind = direct, copyOut = false>]} {
      talos.sv.statement.case <{check_kind = 1 : i32, condition_kind = 0 : i32, has_default = true, item_count = 2 : i64, item_label_counts = array<i64: 1, 1>, node_id = 1 : i64}> {
        talos.sv.expression.named_value <{node_id = 2 : i64, referenced_path = "top.selector", referenced_symbol = @selector, semantic_type = !logic2}> {}
        talos.sv.expression.integer_literal <{constant_value = "2'bx0", node_id = 3 : i64, semantic_type = !logic2}> {}
        talos.sv.expression.integer_literal <{constant_value = "2'bz0", node_id = 4 : i64, semantic_type = !logic2}> {}
        talos.sv.statement.empty <{node_id = 5 : i64}> {}
        talos.sv.statement.empty <{node_id = 6 : i64}> {}
        talos.sv.statement.empty <{node_id = 7 : i64}> {}
      }
      simulation.return
    }
  }
// CHECK-NOT: simulation.display
// CHECK-NOT: multiple matches
  simulation.design @casez {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !simulation.packed_array<1 : 0 x !simulation.logic<1>> design
    simulation.code_unit.decl 5 in 0 always_comb hierarchy "casez"
    // CHECK-LABEL: simulation.design @casez
    simulation.func @casez(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %selector: !simulation.ref<!simulation.packed_array<1 : 0 x !simulation.logic<1>>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 4 : i32, code_unit_id = 5 : i64}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.selector", argument = 1, kind = direct, copyOut = false>]} {
      talos.sv.statement.case <{check_kind = 1 : i32, condition_kind = 2 : i32, has_default = true, item_count = 2 : i64, item_label_counts = array<i64: 1, 1>, node_id = 1 : i64}> {
        talos.sv.expression.named_value <{node_id = 2 : i64, referenced_path = "top.selector", referenced_symbol = @selector, semantic_type = !logic2}> {}
        talos.sv.expression.integer_literal <{constant_value = "2'b00", node_id = 3 : i64, semantic_type = !logic2}> {}
        talos.sv.expression.integer_literal <{constant_value = "2'b01", node_id = 4 : i64, semantic_type = !logic2}> {}
        talos.sv.statement.empty <{node_id = 5 : i64}> {}
        talos.sv.statement.empty <{node_id = 6 : i64}> {}
        talos.sv.statement.empty <{node_id = 7 : i64}> {}
      }
      simulation.return
    }
  }
// CHECK: multiple matches
  simulation.design @casex {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !simulation.packed_array<1 : 0 x !simulation.logic<1>> design
    simulation.code_unit.decl 6 in 0 always_comb hierarchy "casex"
    // CHECK-LABEL: simulation.design @casex
    simulation.func @casex(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %selector: !simulation.ref<!simulation.packed_array<1 : 0 x !simulation.logic<1>>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 4 : i32, code_unit_id = 6 : i64}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.selector", argument = 1, kind = direct, copyOut = false>]} {
      talos.sv.statement.case <{check_kind = 1 : i32, condition_kind = 1 : i32, has_default = true, item_count = 2 : i64, item_label_counts = array<i64: 1, 1>, node_id = 1 : i64}> {
        talos.sv.expression.named_value <{node_id = 2 : i64, referenced_path = "top.selector", referenced_symbol = @selector, semantic_type = !logic2}> {}
        talos.sv.expression.integer_literal <{constant_value = "2'b00", node_id = 3 : i64, semantic_type = !logic2}> {}
        talos.sv.expression.integer_literal <{constant_value = "2'b01", node_id = 4 : i64, semantic_type = !logic2}> {}
        talos.sv.statement.empty <{node_id = 5 : i64}> {}
        talos.sv.statement.empty <{node_id = 6 : i64}> {}
        talos.sv.statement.empty <{node_id = 7 : i64}> {}
      }
      simulation.return
    }
  }
// CHECK: multiple matches
  simulation.design @no_default {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !simulation.packed_array<1 : 0 x !simulation.logic<1>> design
    simulation.code_unit.decl 7 in 0 always_comb hierarchy "no_default"
    // CHECK-LABEL: simulation.design @no_default
    simulation.func @no_default(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %selector: !simulation.ref<!simulation.packed_array<1 : 0 x !simulation.logic<1>>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 4 : i32, code_unit_id = 7 : i64}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.selector", argument = 1, kind = direct, copyOut = false>]} {
      talos.sv.statement.case <{check_kind = 1 : i32, condition_kind = 0 : i32, has_default = false, item_count = 2 : i64, item_label_counts = array<i64: 1, 1>, node_id = 1 : i64}> {
        talos.sv.expression.named_value <{node_id = 2 : i64, referenced_path = "top.selector", referenced_symbol = @selector, semantic_type = !logic2}> {}
        talos.sv.expression.integer_literal <{constant_value = "2'b00", node_id = 3 : i64, semantic_type = !logic2}> {}
        talos.sv.expression.integer_literal <{constant_value = "2'b01", node_id = 4 : i64, semantic_type = !logic2}> {}
        talos.sv.statement.empty <{node_id = 5 : i64}> {}
        talos.sv.statement.empty <{node_id = 6 : i64}> {}
      }
      simulation.return
    }
  }
// CHECK-NOT: multiple matches
// CHECK: unique case violation: no match
  simulation.design @unique0 {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !simulation.packed_array<1 : 0 x !simulation.logic<1>> design
    simulation.code_unit.decl 8 in 0 always_comb hierarchy "unique0"
    // CHECK-LABEL: simulation.design @unique0
    simulation.func @unique0(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %selector: !simulation.ref<!simulation.packed_array<1 : 0 x !simulation.logic<1>>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 4 : i32, code_unit_id = 8 : i64}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.selector", argument = 1, kind = direct, copyOut = false>]} {
      talos.sv.statement.case <{check_kind = 2 : i32, condition_kind = 0 : i32, has_default = false, item_count = 2 : i64, item_label_counts = array<i64: 1, 1>, node_id = 1 : i64}> {
        talos.sv.expression.named_value <{node_id = 2 : i64, referenced_path = "top.selector", referenced_symbol = @selector, semantic_type = !logic2}> {}
        talos.sv.expression.integer_literal <{constant_value = "2'b00", node_id = 3 : i64, semantic_type = !logic2}> {}
        talos.sv.expression.integer_literal <{constant_value = "2'b01", node_id = 4 : i64, semantic_type = !logic2}> {}
        talos.sv.statement.empty <{node_id = 5 : i64}> {}
        talos.sv.statement.empty <{node_id = 6 : i64}> {}
      }
      simulation.return
    }
  }
// CHECK-NOT: simulation.display
// CHECK-NOT: multiple matches
  // IEEE 1800-2023 12.5.1: a two-state selector cannot introduce wildcard
  // bits, but an X/Z label can still overlap another item. Eliminate only
  // the impossible multiple-match checks; four-state selector tests above
  // retain theirs. No unique assumption excludes any selector value.
  simulation.design @casez_two_state {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !simulation.packed_array<1 : 0 x i1> design
    simulation.code_unit.decl 5 in 0 always_comb hierarchy "casez_two_state"
    // CHECK-LABEL: simulation.design @casez_two_state
    simulation.func @casez_two_state(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %selector: !simulation.ref<!simulation.packed_array<1 : 0 x i1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 4 : i32, code_unit_id = 5 : i64}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.selector", argument = 1, kind = direct, copyOut = false>]} {
      talos.sv.statement.case <{check_kind = 1 : i32, condition_kind = 2 : i32, has_default = true, item_count = 2 : i64, item_label_counts = array<i64: 1, 1>, node_id = 1 : i64}> {
        talos.sv.expression.named_value <{node_id = 2 : i64, referenced_path = "top.selector", referenced_symbol = @selector, semantic_type = !bit2}> {}
        talos.sv.expression.integer_literal <{constant_value = "2'b00", node_id = 3 : i64, semantic_type = !logic2}> {}
        talos.sv.expression.integer_literal <{constant_value = "2'b01", node_id = 4 : i64, semantic_type = !logic2}> {}
        talos.sv.statement.empty <{node_id = 5 : i64}> {}
        talos.sv.statement.empty <{node_id = 6 : i64}> {}
        talos.sv.statement.empty <{node_id = 7 : i64}> {}
      }
      simulation.return
    }
  }
// CHECK-NOT: simulation.assert.deferred_enqueue
// CHECK-NOT: simulation.spawn
// CHECK-NOT: multiple matches
  simulation.design @casex_two_state {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !simulation.packed_array<1 : 0 x i1> design
    simulation.code_unit.decl 5 in 0 always_comb hierarchy "casex_two_state"
    // CHECK-LABEL: simulation.design @casex_two_state
    simulation.func @casex_two_state(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %selector: !simulation.ref<!simulation.packed_array<1 : 0 x i1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 4 : i32, code_unit_id = 5 : i64}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.selector", argument = 1, kind = direct, copyOut = false>]} {
      talos.sv.statement.case <{check_kind = 1 : i32, condition_kind = 1 : i32, has_default = true, item_count = 2 : i64, item_label_counts = array<i64: 1, 1>, node_id = 1 : i64}> {
        talos.sv.expression.named_value <{node_id = 2 : i64, referenced_path = "top.selector", referenced_symbol = @selector, semantic_type = !bit2}> {}
        talos.sv.expression.integer_literal <{constant_value = "2'b00", node_id = 3 : i64, semantic_type = !logic2}> {}
        talos.sv.expression.integer_literal <{constant_value = "2'b01", node_id = 4 : i64, semantic_type = !logic2}> {}
        talos.sv.statement.empty <{node_id = 5 : i64}> {}
        talos.sv.statement.empty <{node_id = 6 : i64}> {}
        talos.sv.statement.empty <{node_id = 7 : i64}> {}
      }
      simulation.return
    }
  }
// CHECK-NOT: simulation.assert.deferred_enqueue
// CHECK-NOT: simulation.spawn
// CHECK-NOT: multiple matches
  simulation.design @casez_two_state_z_label {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !simulation.packed_array<1 : 0 x i1> design
    simulation.code_unit.decl 5 in 0 always_comb hierarchy "casez_two_state_z_label"
    // CHECK-LABEL: simulation.design @casez_two_state_z_label
    simulation.func @casez_two_state_z_label(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %selector: !simulation.ref<!simulation.packed_array<1 : 0 x i1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 4 : i32, code_unit_id = 5 : i64}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.selector", argument = 1, kind = direct, copyOut = false>]} {
      talos.sv.statement.case <{check_kind = 1 : i32, condition_kind = 2 : i32, has_default = true, item_count = 2 : i64, item_label_counts = array<i64: 1, 1>, node_id = 1 : i64}> {
        talos.sv.expression.named_value <{node_id = 2 : i64, referenced_path = "top.selector", referenced_symbol = @selector, semantic_type = !bit2}> {}
        talos.sv.expression.integer_literal <{constant_value = "2'bz0", node_id = 3 : i64, semantic_type = !logic2}> {}
        talos.sv.expression.integer_literal <{constant_value = "2'b00", node_id = 4 : i64, semantic_type = !logic2}> {}
        talos.sv.statement.empty <{node_id = 5 : i64}> {}
        talos.sv.statement.empty <{node_id = 6 : i64}> {}
        talos.sv.statement.empty <{node_id = 7 : i64}> {}
      }
      simulation.return
    }
  }
// CHECK: multiple matches
  simulation.design @casex_two_state_x_label {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !simulation.packed_array<1 : 0 x i1> design
    simulation.code_unit.decl 5 in 0 always_comb hierarchy "casex_two_state_x_label"
    // CHECK-LABEL: simulation.design @casex_two_state_x_label
    simulation.func @casex_two_state_x_label(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %selector: !simulation.ref<!simulation.packed_array<1 : 0 x i1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 4 : i32, code_unit_id = 5 : i64}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.selector", argument = 1, kind = direct, copyOut = false>]} {
      talos.sv.statement.case <{check_kind = 1 : i32, condition_kind = 1 : i32, has_default = true, item_count = 2 : i64, item_label_counts = array<i64: 1, 1>, node_id = 1 : i64}> {
        talos.sv.expression.named_value <{node_id = 2 : i64, referenced_path = "top.selector", referenced_symbol = @selector, semantic_type = !bit2}> {}
        talos.sv.expression.integer_literal <{constant_value = "2'bx0", node_id = 3 : i64, semantic_type = !logic2}> {}
        talos.sv.expression.integer_literal <{constant_value = "2'b00", node_id = 4 : i64, semantic_type = !logic2}> {}
        talos.sv.statement.empty <{node_id = 5 : i64}> {}
        talos.sv.statement.empty <{node_id = 6 : i64}> {}
        talos.sv.statement.empty <{node_id = 7 : i64}> {}
      }
      simulation.return
    }
  }
// CHECK: multiple matches
  // Two-state execution spells the wildcard of `2'b1?` as 0 and keeps it as the
  // label's pattern. The label still matches 2'b11.
  simulation.design @casez_two_state_pattern {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !simulation.packed_array<1 : 0 x i1> design
    simulation.code_unit.decl 5 in 0 always_comb hierarchy "casez_two_state_pattern"
    // CHECK-LABEL: simulation.design @casez_two_state_pattern
    simulation.func @casez_two_state_pattern(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %selector: !simulation.ref<!simulation.packed_array<1 : 0 x i1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 4 : i32, code_unit_id = 5 : i64}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.selector", argument = 1, kind = direct, copyOut = false>]} {
      talos.sv.statement.case <{check_kind = 1 : i32, condition_kind = 2 : i32, has_default = true, item_count = 2 : i64, item_label_counts = array<i64: 1, 1>, node_id = 1 : i64}> {
        talos.sv.expression.named_value <{node_id = 2 : i64, referenced_path = "top.selector", referenced_symbol = @selector, semantic_type = !bit2}> {}
        talos.sv.expression.integer_literal <{constant_value = "2'b10", node_id = 3 : i64, semantic_type = !logic2}> attributes {two_state_pattern = "2'b1z"} {}
        talos.sv.expression.integer_literal <{constant_value = "2'b11", node_id = 4 : i64, semantic_type = !logic2}> {}
        talos.sv.statement.empty <{node_id = 5 : i64}> {}
        talos.sv.statement.empty <{node_id = 6 : i64}> {}
        talos.sv.statement.empty <{node_id = 7 : i64}> {}
      }
      simulation.return
    }
  }
// CHECK: multiple matches
  simulation.design @casez_two_state_no_default {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !simulation.packed_array<1 : 0 x i1> design
    simulation.code_unit.decl 5 in 0 always_comb hierarchy "casez_two_state_no_default"
    // CHECK-LABEL: simulation.design @casez_two_state_no_default
    simulation.func @casez_two_state_no_default(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %selector: !simulation.ref<!simulation.packed_array<1 : 0 x i1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 4 : i32, code_unit_id = 5 : i64}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.selector", argument = 1, kind = direct, copyOut = false>]} {
      talos.sv.statement.case <{check_kind = 1 : i32, condition_kind = 2 : i32, has_default = false, item_count = 2 : i64, item_label_counts = array<i64: 1, 1>, node_id = 1 : i64}> {
        talos.sv.expression.named_value <{node_id = 2 : i64, referenced_path = "top.selector", referenced_symbol = @selector, semantic_type = !bit2}> {}
        talos.sv.expression.integer_literal <{constant_value = "2'b00", node_id = 3 : i64, semantic_type = !logic2}> {}
        talos.sv.expression.integer_literal <{constant_value = "2'b01", node_id = 4 : i64, semantic_type = !logic2}> {}
        talos.sv.statement.empty <{node_id = 5 : i64}> {}
        talos.sv.statement.empty <{node_id = 6 : i64}> {}
      }
      simulation.return
    }
  }
// CHECK-NOT: multiple matches
// CHECK: unique case violation: no match
  simulation.design @casez_two_state_unique0 {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !simulation.packed_array<1 : 0 x i1> design
    simulation.code_unit.decl 5 in 0 always_comb hierarchy "casez_two_state_unique0"
    // CHECK-LABEL: simulation.design @casez_two_state_unique0
    simulation.func @casez_two_state_unique0(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %selector: !simulation.ref<!simulation.packed_array<1 : 0 x i1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 4 : i32, code_unit_id = 5 : i64}> attributes {simulation.bindings = [#simulation.argument_binding<path = "top.selector", argument = 1, kind = direct, copyOut = false>]} {
      talos.sv.statement.case <{check_kind = 2 : i32, condition_kind = 2 : i32, has_default = false, item_count = 2 : i64, item_label_counts = array<i64: 1, 1>, node_id = 1 : i64}> {
        talos.sv.expression.named_value <{node_id = 2 : i64, referenced_path = "top.selector", referenced_symbol = @selector, semantic_type = !bit2}> {}
        talos.sv.expression.integer_literal <{constant_value = "2'b00", node_id = 3 : i64, semantic_type = !logic2}> {}
        talos.sv.expression.integer_literal <{constant_value = "2'b01", node_id = 4 : i64, semantic_type = !logic2}> {}
        talos.sv.statement.empty <{node_id = 5 : i64}> {}
        talos.sv.statement.empty <{node_id = 6 : i64}> {}
      }
      simulation.return
    }
  }
// CHECK-NOT: simulation.assert.deferred_enqueue
// CHECK-NOT: simulation.spawn
// CHECK-NOT: multiple matches
}
