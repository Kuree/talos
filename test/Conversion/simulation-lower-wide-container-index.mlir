// RUN: talos-opt %s --pass-pipeline='builtin.module(talos-sim-prepare-unit-lowering,simulation.design(simulation.func(talos-sim-lower-unit)))' | FileCheck %s

// IEEE 1800-2023 7.4.5, 7.10.1: a queue index outside 0...$+1 is invalid, so
// writing through it does nothing. An index wider than 64 bits saturates to
// the int64 range instead of wrapping, so a value of 2**64 stays out of range
// rather than selecting element 0, and a large negative value stays negative.
//
//   int q[$]; logic [127:0] big; bit signed [127:0] neg;
//   q[big] = 9;   q[neg] = 9;

!int = !talos.integral<32, true, false, 31 : 0, int>
!logic128 = !talos.ranged_packed_array<127 : 0 x
    !talos.integral<1, false, true, 0 : 0, logic>>
!bit128 = !talos.ranged_packed_array<127 : 0 x
    !talos.integral<1, true, false, 0 : 0, bit>>
!queue = !talos.queue<!int, 0>
!sim_queue = !simulation.queue<i32, 0>

module {
  simulation.design @wide_index {
    simulation.scope.decl 0
    simulation.code_unit.decl 9400001 in 0 initial
        hierarchy "test.wide_index.9400001"
    simulation.code_unit.decl 9400002 in 0 initial
        hierarchy "test.wide_index.9400002"
    simulation.storage.decl 0 in 0 : !sim_queue design hierarchy "top.q"
    simulation.storage.decl 1 in 0 : !simulation.logic<128> design
        hierarchy "top.big"
    simulation.storage.decl 2 in 0 : i128 design hierarchy "top.neg"

    // An unsigned index above the int64 maximum becomes the maximum.
    // CHECK-LABEL: simulation.func @unsigned_index
    // CHECK: %[[BITS:.*]] = simulation.logic.to_bits %{{.*}} : !simulation.logic<128> -> i128
    // CHECK: %[[MAX:.*]] = arith.constant 9223372036854775807 : i128
    // CHECK: %[[ABOVE:.*]] = arith.cmpi ugt, %[[BITS]], %[[MAX]] : i128
    // CHECK: %[[SAT:.*]] = arith.select %[[ABOVE]], %[[MAX]], %[[BITS]] : i128
    // CHECK: arith.trunci %[[SAT]] : i128 to i64
    simulation.func @unsigned_index(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %q: !simulation.ref<!sim_queue>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 0 : i64},
        %index: !simulation.ref<!simulation.logic<128>>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 1 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 9400001 : i64}> attributes {
          simulation.delay_scale = 1 : i64,
          simulation.hierarchical_name = "top",
          simulation.bindings = [
            #simulation.argument_binding<path = "top.q", argument = 1,
                kind = direct, copyOut = false>,
            #simulation.argument_binding<path = "top.big", argument = 2,
                kind = direct, copyOut = false>
          ]
        } {
      talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
        talos.sv.expression.assignment <{
            node_id = 2 : i64, assignment_kind = 0 : i32,
            semantic_type = !int}> attributes {is_signed = true} {
          talos.sv.expression.element_select <{
              node_id = 3 : i64, semantic_type = !int}> attributes {
              is_signed = true} {
            talos.sv.expression.named_value <{
                node_id = 4 : i64, referenced_path = "top.q",
                referenced_symbol = @q, semantic_type = !queue}> {
            }
            talos.sv.expression.named_value <{
                node_id = 5 : i64, referenced_path = "top.big",
                referenced_symbol = @big, semantic_type = !logic128}> attributes {
                is_signed = false} {
            }
          }
          talos.sv.expression.integer_literal <{
              node_id = 6 : i64, constant_value = "9",
              is_declared_unsized = true, semantic_type = !int}> attributes {
              is_signed = true} {
          }
        }
      }
      simulation.return
    }

    // A signed index saturates at both ends.
    // CHECK-LABEL: simulation.func @signed_index
    // CHECK: %[[SMAX:.*]] = arith.constant 9223372036854775807 : i128
    // CHECK: %[[SABOVE:.*]] = arith.cmpi sgt, %[[SBITS:.*]], %[[SMAX]] : i128
    // CHECK: %[[UPPER:.*]] = arith.select %[[SABOVE]], %[[SMAX]], %[[SBITS]] : i128
    // CHECK: %[[SMIN:.*]] = arith.constant -9223372036854775808 : i128
    // CHECK: %[[BELOW:.*]] = arith.cmpi slt, %[[SBITS]], %[[SMIN]] : i128
    // CHECK: %[[BOTH:.*]] = arith.select %[[BELOW]], %[[SMIN]], %[[UPPER]] : i128
    // CHECK: arith.trunci %[[BOTH]] : i128 to i64
    simulation.func @signed_index(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %q: !simulation.ref<!sim_queue>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 0 : i64},
        %index: !simulation.ref<i128>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 2 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 9400002 : i64}> attributes {
          simulation.delay_scale = 1 : i64,
          simulation.hierarchical_name = "top",
          simulation.bindings = [
            #simulation.argument_binding<path = "top.q", argument = 1,
                kind = direct, copyOut = false>,
            #simulation.argument_binding<path = "top.neg", argument = 2,
                kind = direct, copyOut = false>
          ]
        } {
      talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
        talos.sv.expression.assignment <{
            node_id = 2 : i64, assignment_kind = 0 : i32,
            semantic_type = !int}> attributes {is_signed = true} {
          talos.sv.expression.element_select <{
              node_id = 3 : i64, semantic_type = !int}> attributes {
              is_signed = true} {
            talos.sv.expression.named_value <{
                node_id = 4 : i64, referenced_path = "top.q",
                referenced_symbol = @q, semantic_type = !queue}> {
            }
            talos.sv.expression.named_value <{
                node_id = 5 : i64, referenced_path = "top.neg",
                referenced_symbol = @neg, semantic_type = !bit128}> attributes {
                is_signed = true} {
            }
          }
          talos.sv.expression.integer_literal <{
              node_id = 6 : i64, constant_value = "9",
              is_declared_unsized = true, semantic_type = !int}> attributes {
              is_signed = true} {
          }
        }
      }
      simulation.return
    }
  }
}
