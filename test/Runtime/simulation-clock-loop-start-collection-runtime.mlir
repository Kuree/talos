// RUN: talos-opt %s \
// RUN:   --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-suspension),talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),talos-sim-insert-gc-polls,encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines)' \
// RUN:   | talos-translate --mlir-to-llvmir \
// RUN:   | %llvm_dist/bin/opt -passes='coro-early,coro-split,coro-cleanup' \
// RUN:   | %llc -filetype=obj -relocation-model=pic -o %t.o
// RUN: %target_cxx %t.o %runtime_link_flags -o %t.exe
// RUN: env TALOS_RT_GC_DIAGNOSTICS=1 %t.exe --execution-tier=native 2>&1 | FileCheck %s

// The start of the prepared clock loop toggles the clock itself for as long as a
// process waits for it in a later region (@observer), here for the whole run:
// the zero delay of @prefix keeps the loop from sharing its slots. Garbage is
// collected there too between time slots, so that the 400 MB that @allocate
// drops, an array at each edge, aren't all kept until the end (IEEE 1800-2023
// 7.5.1, 4.4).

// The end of the simulation is a collection point as well: one isn't enough.
// CHECK: talos-gc-diagnostics {{.*}} designated={{([5-9]|[1-9][0-9]+)}} {{.*}} polled=1

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  schedule.native_scheduler = 3 : i32
} {
  simulation.design @bootstrap {
    simulation.scope.decl 0 hierarchy "t"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "t.root"
    simulation.code_unit.decl 2 in 0 always hierarchy "t.clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "t.allocate"
    simulation.code_unit.decl 4 in 0 always hierarchy "t.observer"
    simulation.code_unit.decl 7 in 0 initial hierarchy "t.prefix"
    simulation.code_unit.decl 8 in 0 initial hierarchy "t.stop"
    simulation.storage.decl 0 in 0 : i1 design hierarchy "t.clk"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %p0 = simulation.spawn @clock(%ctx, %clk) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      %p1 = simulation.spawn @allocate(%ctx, %clk) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      %p2 = simulation.spawn @observer(%ctx, %clk) : !simulation.context, !simulation.ref<i1> -> !simulation.process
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
    simulation.func @allocate(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^run <{site = #schedule.continuation<id = 2>}> : !simulation.ref<i1>
    ^run:
      %size = arith.constant 4000000 : i64
      %array = simulation.container.create %size <{alignment = 1 : i64, bit_width = 8 : i64, bound = 0 : i64, container_kind = #simulation.container_kind<dynamic_array>, element_flags = #simulation.element_flags<none>, element_kind = #simulation.element_kind<bits>, trace_kinds = array<i32>, trace_offsets = array<i64>, type_id = 627981701265227156 : i64, value_size = 1 : i64}> : (i64) -> !simulation.dynamic_array<i8>
      %count = simulation.container.size %array : (!simulation.dynamic_array<i8>) -> i64
      %none = arith.constant 0 : i64
      %empty = arith.cmpi eq, %count, %none : i64
      cf.cond_br %empty, ^report, ^wait
    ^report:
      %text = simulation.bytes.constant "empty"
      %stdout = arith.constant 1 : i32
      simulation.display %ctx to %stdout(%text) newline = true radix = <decimal> flags = [0] : !simulation.bytes
      cf.br ^wait
    }
    simulation.func @observer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^wait <{resume_region = 8 : i32, site = #schedule.continuation<id = 3>}> : !simulation.ref<i1>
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
      %end = simulation.time.constant 1000
      simulation.suspend.delay %end to ^finish <{site = #schedule.continuation<id = 10>, timing = #schedule.timing_site<id = 3, kind = calendar>}>
    ^finish:
      %status = arith.constant 0 : i32
      simulation.finish %ctx, %status
      simulation.return
    }
  }
}
