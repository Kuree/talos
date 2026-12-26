// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-process-cfg),talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines,materialize-runtime-byte-globals)' -o /dev/null 2>&1 | FileCheck %s

// A clocking block has the event @(q), and q is a register. The only process
// that waits for q is the copy, which generated code serves, so q could be
// committed in a batch that tells the runtime nothing. The runtime has to see
// each change of q all the same, for a `##0` or a drive later in the time step
// (IEEE 1800-2023 14.10, 14.11, 14.16).
// CHECK: talos native NBA batch: candidates=0 roots=1

!ref = !simulation.ref<i1>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", native.closed_executable, native.debug_timing, schedule.native_scheduler = 3 : i32} {
  simulation.design @clocking_event {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always_ff hierarchy "writer"
    simulation.code_unit.decl 4 in 0 always_comb hierarchy "forward"
    simulation.code_unit.decl 5 in 0 always hierarchy "observer"
    simulation.code_unit.decl 6 in 0 initial hierarchy "stop"
    simulation.code_unit.decl 7 in 0 fork hierarchy "completed"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %c = simulation.context.storage %ctx[0] : !ref
      %q = simulation.context.storage %ctx[1] : !ref
      %y = simulation.context.storage %ctx[2] : !ref
      %p = simulation.spawn @clock(%ctx, %c) : !simulation.context, !ref -> !simulation.process
      %r = simulation.spawn @writer(%ctx, %c, %q) : !simulation.context, !ref, !ref -> !simulation.process
      %s = simulation.spawn @forward(%ctx, %q, %y) : !simulation.context, !ref, !ref -> !simulation.process
      simulation.clocking_output.track change %q width 1 : !ref
      %t = simulation.spawn @observer(%ctx, %y) : !simulation.context, !ref -> !simulation.process
      %u = simulation.spawn @stop(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %c: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %d = simulation.time.constant 5
      simulation.suspend.delay %d to ^tick
    ^tick:
      %v = simulation.ref.load %c : !ref -> i1
      %one = arith.constant true
      %n = arith.xori %v, %one : i1
      simulation.ref.store %n to %c : i1, !ref
      cf.br ^wait
    }
    simulation.func private @writer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %c: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %q: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 5 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %c to ^assign : !ref
    ^assign:
      %v = simulation.ref.load %q : !ref -> i1
      %one = arith.constant true
      %n = arith.xori %v, %one : i1
      simulation.nba.enqueue %n to %q : (i1, !ref) -> ()
      cf.br ^wait
    }
    simulation.func private @forward(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %q: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %y: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 4 : i32, code_unit_id = 4 : i64}> {
      cf.br ^copy
    ^copy:
      %v = simulation.ref.load %q : !ref -> i1
      simulation.ref.store %v to %y : i1, !ref
      simulation.suspend.change %q to ^copy : !ref
    }
    simulation.func private @observer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %y: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 3 : i32, code_unit_id = 5 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %y to ^report : !ref
    ^report:
      %now = simulation.time.now %ctx
      %fd = arith.constant 1 : i32
      %fmt = simulation.bytes.constant "rise %d"
      simulation.display %ctx to %fd(%fmt, %now) newline = true radix = <decimal> flags = [0, 0] : !simulation.bytes, i64
      cf.br ^wait
    }
    simulation.func private @stop(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 6 : i64}> {
      %d = simulation.time.constant 31
      simulation.suspend.delay %d to ^end
    ^end:
      %child = simulation.spawn @completed(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func private @completed(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 13 : i32, code_unit_id = 7 : i64}> {
      %exit = arith.constant 0 : i32
      simulation.finish %ctx, %exit
      simulation.return
    }
  }
}
