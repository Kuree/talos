// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' | FileCheck %s

// The two pass switches reach both delay expressions. Either control can
// read either delay at run time. In the graph one control carries the reads
// and orders the group with the writer of the delay (4.9.5, 28.8, 28.16).
// CHECK: id = [[A:[0-9]+]], function = @a, block = 0
// CHECK-NOT: effect = read, resource = storage
// CHECK-SAME: id = [[B:[0-9]+]], function = @b, block = 0
// CHECK-SAME: effect = read, resource = storage, target = descriptor, descriptor = 0,
// CHECK-SAME: effect = read, resource = storage, target = descriptor, descriptor = 1,
// CHECK-SAME: id = [[W:[0-9]+]], function = @writer, block = 0
// CHECK-SAME: source = [[A]], target = [[B]], kind = conflict
// CHECK-SAME: source = [[B]], target = [[W]], kind = conflict
!ctx = !simulation.context
!bit = !simulation.logic<1>
!net = !simulation.net<!bit>
module {
  simulation.design @delays {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 design
    simulation.storage.decl 1 in 0 : i32 design
    simulation.net.decl 0 in 0 : !bit design
    simulation.net.decl 1 in 0 : !bit design <{propagation_delays = array<i64: 0, 0, 0>}>
    simulation.net.decl 2 in 0 : !bit design <{propagation_delays = array<i64: 0, 0, 0>}>
    simulation.net.pass.decl 0 in 0 0[0] to 1[0] width 1 reversed = false {controlled = true}
    simulation.net.pass.decl 1 in 0 0[0] to 2[0] width 1 reversed = false {controlled = true}
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 continuous hierarchy "a"
    simulation.code_unit.decl 3 in 0 continuous hierarchy "b"
    simulation.code_unit.decl 4 in 0 observer hierarchy "left"
    simulation.code_unit.decl 5 in 0 observer hierarchy "right"
    simulation.code_unit.decl 6 in 0 initial hierarchy "writer"

    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %n = simulation.context.net %ctx[1] : !net
      %m = simulation.context.net %ctx[2] : !net
      simulation.net.attach_delay_evaluator %ctx, %n using @left id 4 : !net
      simulation.net.attach_delay_evaluator %ctx, %m using @right id 5 : !net
      %a = simulation.spawn @a(%ctx) : !ctx -> !simulation.process
      %b = simulation.spawn @b(%ctx) : !ctx -> !simulation.process
      %w = simulation.spawn @writer(%ctx) : !ctx -> !simulation.process
      simulation.return
    }
    simulation.func @a(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 2 : i64, entry_kind = 7 : i32}> {
      %one = simulation.logic.constant true, false : !bit
      simulation.net.pass.control 0 = %one : !bit
      simulation.return
    }
    simulation.func @b(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 3 : i64, entry_kind = 7 : i32}> {
      %one = simulation.logic.constant true, false : !bit
      simulation.net.pass.control 1 = %one : !bit
      simulation.return
    }
    simulation.func private @left(%ctx: !ctx {simulation.capture_kind = 0 : i32}) -> i192 <{code_unit_id = 4 : i64, entry_kind = 14 : i32}> {
      %a = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      %t = simulation.ref.load %a : !simulation.ref<i32> -> i32
      %v = arith.extui %t : i32 to i192
      simulation.return %v : i192
    }
    simulation.func private @right(%ctx: !ctx {simulation.capture_kind = 0 : i32}) -> i192 <{code_unit_id = 5 : i64, entry_kind = 14 : i32}> {
      %a = simulation.context.storage %ctx[1] : !simulation.ref<i32>
      %t = simulation.ref.load %a : !simulation.ref<i32> -> i32
      %v = arith.extui %t : i32 to i192
      simulation.return %v : i192
    }
    simulation.func @writer(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 6 : i64, entry_kind = 1 : i32}> {
      %a = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      %one = arith.constant 1 : i32
      simulation.ref.store %one to %a : i32, !simulation.ref<i32>
      simulation.return
    }
  }
}
