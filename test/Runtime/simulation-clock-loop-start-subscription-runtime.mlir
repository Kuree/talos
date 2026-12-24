// RUN: talos-opt %s \
// RUN:   --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-suspension),talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines)' \
// RUN:   | talos-translate --mlir-to-llvmir \
// RUN:   | %llvm_dist/bin/opt -passes='coro-early,coro-split,coro-cleanup' \
// RUN:   | %llc -filetype=obj -relocation-model=pic -o %t.o
// RUN: %target_cxx %t.o %runtime_link_flags -o %t.exe
// RUN: %t.exe --execution-tier=native | FileCheck %s
// RUN: %t.exe --execution-tier=bytecode | FileCheck %s

// The start of the prepared clock loop toggles the clock itself while a process
// waits for it in a later region (@observer), and wakes only the waits of the
// static table. A process that comes back from a task waits with a
// subscription: @edges for the clock, @values for what the slot's NBA changes.
// Both must see each event (IEEE 1800-2023 9.4.2, 13.3). The delays of @edges
// end between two edges, those of @values in the time slot of an edge. The
// computed delay of @prefix keeps the loop from sharing its slots.

// CHECK-DAG: edge 5{{$}}
// CHECK-DAG: edge 35{{$}}
// CHECK-DAG: edge 65{{$}}
// CHECK-DAG: edge 95{{$}}
// CHECK-DAG: value 5{{$}}
// CHECK-DAG: value 25{{$}}
// CHECK-DAG: value 45{{$}}
// CHECK-DAG: value 65{{$}}
// CHECK-DAG: value 85{{$}}

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  schedule.native_scheduler = 3 : i32
} {
  simulation.design @bootstrap {
    simulation.scope.decl 0 hierarchy "t"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "t.root"
    simulation.code_unit.decl 2 in 0 always hierarchy "t.clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "t.count"
    simulation.code_unit.decl 4 in 0 always hierarchy "t.observer"
    simulation.code_unit.decl 5 in 0 always hierarchy "t.edges"
    simulation.code_unit.decl 6 in 0 always hierarchy "t.values"
    simulation.code_unit.decl 7 in 0 initial hierarchy "t.prefix"
    simulation.code_unit.decl 8 in 0 initial hierarchy "t.stop"
    simulation.code_unit.decl 9 in 0 task hierarchy "t.pause"
    simulation.storage.decl 0 in 0 : i1 design hierarchy "t.clk"
    simulation.storage.decl 1 in 0 : i32 design hierarchy "t.n"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %n = simulation.context.storage %ctx[1] : !simulation.ref<i32>
      %p0 = simulation.spawn @clock(%ctx, %clk) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      %p1 = simulation.spawn @count(%ctx, %clk, %n) : !simulation.context, !simulation.ref<i1>, !simulation.ref<i32> -> !simulation.process
      %p2 = simulation.spawn @observer(%ctx, %clk) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      %p3 = simulation.spawn @edges(%ctx, %clk) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      %p4 = simulation.spawn @values(%ctx, %n) : !simulation.context, !simulation.ref<i32> -> !simulation.process
      %p5 = simulation.spawn @prefix(%ctx) : !simulation.context -> !simulation.process
      %p6 = simulation.spawn @stop(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 5
      simulation.suspend.delay %delay to ^toggle <{site = #schedule.continuation<id = 1>, timing = #schedule.timing_site<id = 0, kind = calendar>}>
    ^toggle:
      %old = simulation.ref.load %clk : !simulation.ref<i1> -> i1
      %true = arith.constant true
      %new = arith.xori %old, %true : i1
      simulation.ref.store %new to %clk : i1, !simulation.ref<i1>
      cf.br ^wait
    }
    simulation.func @count(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %n: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^run <{site = #schedule.continuation<id = 2>}> : !simulation.ref<i1>
    ^run:
      %old = simulation.ref.load %n : !simulation.ref<i32> -> i32
      %one = arith.constant 1 : i32
      %new = arith.addi %old, %one : i32
      simulation.nba.enqueue %new to %n : (i32, !simulation.ref<i32>) -> ()
      cf.br ^wait
    }
    simulation.func @observer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^wait <{resume_region = 8 : i32, site = #schedule.continuation<id = 3>}> : !simulation.ref<i1>
    }
    simulation.func @edges(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 5 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^run <{site = #schedule.continuation<id = 4>}> : !simulation.ref<i1>
    ^run:
      %now = simulation.time.now %ctx
      %format = simulation.bytes.constant "edge %0d"
      %stdout = arith.constant 1 : i32
      simulation.display %ctx to %stdout(%format, %now) newline = true radix = <decimal> flags = [0, 0] : !simulation.bytes, i64
      %delay = simulation.time.constant 28
      simulation.task.call @pause(%ctx, %delay) arguments 2 to ^wait <{site = #schedule.continuation<id = 5>}> : !simulation.context, !simulation.time
    }
    simulation.func @values(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %n: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 6 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.change %n to ^run <{site = #schedule.continuation<id = 6>}> : !simulation.ref<i32>
    ^run:
      %now = simulation.time.now %ctx
      %format = simulation.bytes.constant "value %0d"
      %stdout = arith.constant 1 : i32
      simulation.display %ctx to %stdout(%format, %now) newline = true radix = <decimal> flags = [0, 0] : !simulation.bytes, i64
      %delay = simulation.time.constant 20
      simulation.task.call @pause(%ctx, %delay) arguments 2 to ^wait <{site = #schedule.continuation<id = 7>}> : !simulation.context, !simulation.time
    }
    simulation.func @prefix(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 7 : i64}> {
      %three = simulation.time.constant 3
      simulation.suspend.delay %three to ^zero <{site = #schedule.continuation<id = 8>, timing = #schedule.timing_site<id = 1, kind = calendar>}>
    ^zero:
      %none = simulation.time.constant 0
      simulation.suspend.delay %none to ^done <{site = #schedule.continuation<id = 9>, timing = #schedule.timing_site<id = 2, kind = calendar>}>
    ^done:
      simulation.return
    }
    simulation.func @stop(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 8 : i64}> {
      %end = simulation.time.constant 100
      simulation.suspend.delay %end to ^finish <{site = #schedule.continuation<id = 10>, timing = #schedule.timing_site<id = 3, kind = calendar>}>
    ^finish:
      %status = arith.constant 0 : i32
      simulation.finish %ctx, %status
      simulation.return
    }
    simulation.func @pause(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %delay: !simulation.time {simulation.capture_kind = 1 : i32})
        <{entry_kind = 12 : i32, code_unit_id = 9 : i64}> {
      simulation.suspend.delay %delay to ^done <{site = #schedule.continuation<id = 11>, timing = #schedule.timing_site<id = 4, kind = calendar>}>
    ^done:
      simulation.return
    }
  }
}
