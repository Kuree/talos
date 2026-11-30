// RUN: talos-opt %s \
// RUN:   --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines)' \
// RUN:   | talos-translate --mlir-to-llvmir \
// RUN:   | %llvm_dist/bin/opt -passes='coro-early,coro-split<reuse-storage>,coro-cleanup' \
// RUN:   | %llc -filetype=obj -relocation-model=pic -o %t.o
// RUN: %target_cxx %t.o %runtime_link_flags -o %t.exe
// RUN: %t.exe --execution-tier=bytecode | FileCheck %s
// RUN: %t.exe --execution-tier=native | FileCheck %s

// A prime-on-spawn child must establish its event wait before the spawning
// parent continues. The parent triggers the event in the same activation, so
// an ordinarily queued child would miss it and never print this message.
// CHECK: primed waiter resumed

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @prime_spawn_event {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 9920000 in 0 root_initializer
        hierarchy "top.root"
    simulation.code_unit.decl 9920001 in 0 initial hierarchy "top.parent"
    simulation.code_unit.decl 9920002 in 0 fork hierarchy "top.waiter"

    simulation.func @__talos_root(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 9920000 : i64}> {
      %parent = simulation.spawn @parent(%ctx) :
          !simulation.context -> !simulation.process
      simulation.return
    }

    simulation.func private @parent(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 9920001 : i64}> {
      %event = simulation.event.create
      %waiter = simulation.spawn @waiter(%ctx, %event) :
          !simulation.context, !simulation.event -> !simulation.process
      simulation.event.trigger %event nonblocking = false
      simulation.return
    }

    simulation.func private @waiter(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %event: !simulation.event {simulation.capture_kind = 1 : i32})
        <{entry_kind = 13 : i32, code_unit_id = 9920002 : i64, internal}> attributes {schedule.detached_controls, schedule.prime_on_spawn} {
      simulation.suspend.event %event to ^resumed

    ^resumed:
      %message = simulation.bytes.constant "primed waiter resumed"
      %stdout = arith.constant 1 : i32
      simulation.display %ctx to %stdout(%message)
          newline = true radix = <decimal> flags = [0] : !simulation.bytes
      simulation.finish %ctx, %stdout
      simulation.return
    }
  }
}
