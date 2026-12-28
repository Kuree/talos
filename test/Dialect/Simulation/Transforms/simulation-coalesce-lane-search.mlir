// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-coalesce-continuous-drivers{vpi=off}))' -o %t 2> %t.log
// RUN: FileCheck %s < %t && FileCheck %s --check-prefix=SEARCH < %t.log

// Two four-state lanes of 16 nested & and |, both commutative (IEEE 1800-2023
// 11.4.8), that differ only in the innermost operand: bits 0 and 5 of `d`,
// which are no contiguous lanes. The lane matcher tries both operand orders
// at every level and fails at the innermost one. It examines each pair of
// lanes once: one pair for each operation, the pair of `s` and the pair of
// `d` bits. Examining a pair again for each path to it takes 2^16 times as
// long. The lanes stay scalar.
// SEARCH: talos coalesce-drivers: candidates=2 merged=2 runs=1 lane-sets=18{{$}}
// CHECK: simulation.func private @bit0.coalesced(
// CHECK: simulation.logic.concat
// CHECK: simulation.driver.drive

!l = !simulation.logic<1>
!bit = !simulation.net<!l>
!word = !simulation.net<!simulation.logic<8>>
!out = !simulation.driver<!simulation.logic<2>>
module attributes {native.debug_timing} {
 simulation.design @nested_lanes {
  simulation.scope.decl 0
  simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
  simulation.code_unit.decl 2 in 0 continuous hierarchy "bit0"
  simulation.code_unit.decl 3 in 0 continuous hierarchy "bit1"
  simulation.net.decl 0 in 0 : !simulation.logic<8> design
  simulation.net.decl 1 in 0 : !l design
  simulation.net.decl 2 in 0 : !simulation.logic<2> design
  simulation.driver.decl 0 in 0 drives 2 : !simulation.logic<2> design <{driven_low = 0 : i64, driven_width = 1 : i64}>
  simulation.driver.decl 1 in 0 drives 2 : !simulation.logic<2> design <{driven_low = 1 : i64, driven_width = 1 : i64}>
  simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
    %d = simulation.context.net %ctx[0] : !word
    %s = simulation.context.net %ctx[1] : !bit
    %o0 = simulation.context.driver %ctx[0] : !out
    %p0 = simulation.spawn @bit0(%ctx, %d, %s, %o0) : !simulation.context, !word, !bit, !out -> !simulation.process
    %o1 = simulation.context.driver %ctx[1] : !out
    %p1 = simulation.spawn @bit1(%ctx, %d, %s, %o1) : !simulation.context, !word, !bit, !out -> !simulation.process
    simulation.return
  }
  simulation.func private @bit0(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %d: !word {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 0 : i64}, %s: !bit {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 1 : i64}, %o: !out {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 7 : i32, code_unit_id = 2 : i64}> {
    cf.br ^body
  ^body:
    %view = simulation.net.extract %d from 0 : !word -> !bit
    %v0 = simulation.net.read %view : !bit -> !l
    %sv = simulation.net.read %s : !bit -> !l
    %v1 = simulation.logic.binary or %v0, %sv : !l
    %v2 = simulation.logic.binary and %v1, %sv : !l
    %v3 = simulation.logic.binary or %v2, %sv : !l
    %v4 = simulation.logic.binary and %v3, %sv : !l
    %v5 = simulation.logic.binary or %v4, %sv : !l
    %v6 = simulation.logic.binary and %v5, %sv : !l
    %v7 = simulation.logic.binary or %v6, %sv : !l
    %v8 = simulation.logic.binary and %v7, %sv : !l
    %v9 = simulation.logic.binary or %v8, %sv : !l
    %v10 = simulation.logic.binary and %v9, %sv : !l
    %v11 = simulation.logic.binary or %v10, %sv : !l
    %v12 = simulation.logic.binary and %v11, %sv : !l
    %v13 = simulation.logic.binary or %v12, %sv : !l
    %v14 = simulation.logic.binary and %v13, %sv : !l
    %v15 = simulation.logic.binary or %v14, %sv : !l
    %v16 = simulation.logic.binary and %v15, %sv : !l
    %t = simulation.driver.extract %o from 0 : !out -> !simulation.driver<!l>
    simulation.driver.drive %t = %v16 : !simulation.driver<!l>, !l
    simulation.suspend.any %view, %s edges [0, 0] to ^body : !bit, !bit
  }
  simulation.func private @bit1(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %d: !word {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 0 : i64}, %s: !bit {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 1 : i64}, %o: !out {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 7 : i32, code_unit_id = 3 : i64}> {
    cf.br ^body
  ^body:
    %view = simulation.net.extract %d from 5 : !word -> !bit
    %v0 = simulation.net.read %view : !bit -> !l
    %sv = simulation.net.read %s : !bit -> !l
    %v1 = simulation.logic.binary or %v0, %sv : !l
    %v2 = simulation.logic.binary and %v1, %sv : !l
    %v3 = simulation.logic.binary or %v2, %sv : !l
    %v4 = simulation.logic.binary and %v3, %sv : !l
    %v5 = simulation.logic.binary or %v4, %sv : !l
    %v6 = simulation.logic.binary and %v5, %sv : !l
    %v7 = simulation.logic.binary or %v6, %sv : !l
    %v8 = simulation.logic.binary and %v7, %sv : !l
    %v9 = simulation.logic.binary or %v8, %sv : !l
    %v10 = simulation.logic.binary and %v9, %sv : !l
    %v11 = simulation.logic.binary or %v10, %sv : !l
    %v12 = simulation.logic.binary and %v11, %sv : !l
    %v13 = simulation.logic.binary or %v12, %sv : !l
    %v14 = simulation.logic.binary and %v13, %sv : !l
    %v15 = simulation.logic.binary or %v14, %sv : !l
    %v16 = simulation.logic.binary and %v15, %sv : !l
    %t = simulation.driver.extract %o from 1 : !out -> !simulation.driver<!l>
    simulation.driver.drive %t = %v16 : !simulation.driver<!l>, !l
    simulation.suspend.any %view, %s edges [0, 0] to ^body : !bit, !bit
  }
 }
}
