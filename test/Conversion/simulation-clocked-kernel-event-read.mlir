// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph))' -o %t.graph.mlir
// RUN: FileCheck %s --check-prefix=GRAPH < %t.graph.mlir
// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-fuse-clocked-kernels))' -o %t.mlir
// RUN: FileCheck %s < %t.mlir

//   always #5 clk <= ~clk;
//   assign port = clk;
//   always @(posedge clk) begin gate <= ~tick; open <= ~tick; seen <= ~tick; tick <= ~tick; end
//   initial #23 $display("%b", open);
//   always begin @(tick); @(posedge port iff gate); end
//   always begin @(tick); @(posedge port iff seen); end     // as an observer
//
// An iff condition is read when the event happens (IEEE 1800-2023 9.4.2.3),
// not when its process begins to wait. The edge of `port` follows the one of
// `clk`, so a condition is read after the kernel ran and before its NBAs apply
// (4.4.2.4): `gate` and `seen` keep their NBAs, while that of `open`, which
// only a later time slot reads, becomes a store.

// GRAPH: compute_graph = #schedule.graph<
// GRAPH-DAG: effect = read, {{.*}}descriptor = 2, {{.*}}trigger = event
// GRAPH-DAG: effect = read, {{.*}}descriptor = 5, {{.*}}trigger = event

// CHECK: simulation.func private @__talos_clocked_
// CHECK-SAME: simulation.descriptor_id = 0 : i64}, %[[GATE:[^:]*]]: {{[^%]*}}descriptor_id = 2 : i64}, %[[OPEN:[^:]*]]: {{[^%]*}}descriptor_id = 3 : i64}, %[[TICK:[^:]*]]: {{[^%]*}}descriptor_id = 4 : i64}, %[[SEEN:[^:]*]]: {{[^%]*}}descriptor_id = 5 : i64}
// CHECK: simulation.nba.enqueue %{{.*}} to %[[GATE]]
// CHECK: simulation.ref.store %{{.*}} to %[[OPEN]] {schedule.eval.nba_equivalent_store}
// CHECK: simulation.nba.enqueue %{{.*}} to %[[SEEN]]
// CHECK: simulation.nba.enqueue %{{.*}} to %[[TICK]]

!ref = !simulation.ref<i1>
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  schedule.native_scheduler = 1 : i32
} {
  simulation.design @event_read {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.storage.decl 3 in 0 : i1 design
    simulation.storage.decl 4 in 0 : i1 design
    simulation.storage.decl 5 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 continuous hierarchy "copy"
    simulation.code_unit.decl 4 in 0 always_ff hierarchy "flop"
    simulation.code_unit.decl 5 in 0 always hierarchy "direct"
    simulation.code_unit.decl 6 in 0 always hierarchy "observed"
    simulation.code_unit.decl 7 in 0 observer hierarchy "value"
    simulation.code_unit.decl 8 in 0 initial hierarchy "report"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      %port = simulation.context.storage %ctx[1] : !ref
      %gate = simulation.context.storage %ctx[2] : !ref
      %open = simulation.context.storage %ctx[3] : !ref
      %tick = simulation.context.storage %ctx[4] : !ref
      %seen = simulation.context.storage %ctx[5] : !ref
      %p0 = simulation.spawn @clock(%ctx, %clk) : !simulation.context, !ref -> !simulation.process
      %p1 = simulation.spawn @copy(%ctx, %clk, %port) : !simulation.context, !ref, !ref -> !simulation.process
      %p2 = simulation.spawn @flop(%ctx, %clk, %gate, %open, %tick, %seen) : !simulation.context, !ref, !ref, !ref, !ref, !ref -> !simulation.process
      %p3 = simulation.spawn @direct(%ctx, %port, %gate, %tick) : !simulation.context, !ref, !ref, !ref -> !simulation.process
      %p4 = simulation.spawn @observed(%ctx, %port, %seen, %tick) : !simulation.context, !ref, !ref, !ref -> !simulation.process
      %p5 = simulation.spawn @report(%ctx, %open) : !simulation.context, !ref -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      %five = simulation.time.constant 5
      %true = arith.constant true
      cf.br ^wait
    ^wait:
      simulation.suspend.delay %five to ^toggle
    ^toggle:
      %v = simulation.ref.load %clk : !ref -> i1
      %t = arith.xori %v, %true : i1
      simulation.nba.enqueue %t to %clk : (i1, !ref) -> ()
      cf.br ^wait
    }
    simulation.func private @copy(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %port: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 7 : i32, code_unit_id = 3 : i64}> {
      cf.br ^copy
    ^copy:
      %v = simulation.ref.load %clk : !ref -> i1
      simulation.ref.store %v to %port : i1, !ref
      simulation.suspend.change %clk to ^copy : !ref
    }
    simulation.func private @flop(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %gate: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %open: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}, %tick: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64}, %seen: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 5 : i64}) <{entry_kind = 5 : i32, code_unit_id = 4 : i64}> {
      %true = arith.constant true
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !ref
    ^body:
      %t = simulation.ref.load %tick : !ref -> i1
      %next = arith.xori %t, %true : i1
      simulation.nba.enqueue %next to %gate : (i1, !ref) -> ()
      simulation.nba.enqueue %next to %open : (i1, !ref) -> ()
      simulation.nba.enqueue %next to %seen : (i1, !ref) -> ()
      simulation.nba.enqueue %next to %tick : (i1, !ref) -> ()
      cf.br ^wait
    }
    simulation.func private @direct(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %port: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %gate: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %tick: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64}) <{entry_kind = 3 : i32, code_unit_id = 5 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.change %tick to ^arm : !ref
    ^arm:
      simulation.suspend.edge_iff posedge %port iff %gate to ^wait : !ref, !ref
    }
    simulation.func private @observed(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %port: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %seen: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 5 : i64}, %tick: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64}) <{entry_kind = 3 : i32, code_unit_id = 6 : i64}> {
      %false = arith.constant false
      cf.br ^wait
    ^wait:
      simulation.suspend.change %tick to ^arm : !ref
    ^arm:
      %clock = simulation.observer.bind @value values(%port, %port : !ref, !ref) captures 1 : !simulation.observer<i1>
      %guard = simulation.observer.bind @value values(%seen, %seen : !ref, !ref) captures 1 : !simulation.observer<i1>
      simulation.suspend.observe %clock, %false, %guard conditions 1 edges [1] indices [0] to ^wait : !simulation.observer<i1>, i1, !simulation.observer<i1>
    }
    simulation.func private @report(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %open: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{entry_kind = 1 : i32, code_unit_id = 8 : i64}> {
      %later = simulation.time.constant 23
      simulation.suspend.delay %later to ^read
    ^read:
      %v = simulation.ref.load %open : !ref -> i1
      %fmt = simulation.bytes.constant "%b"
      %channel = arith.constant 1 : i32
      simulation.display %ctx to %channel(%fmt, %v) newline = true radix = <decimal> flags = [0, 0] <{scope = "report"}> : !simulation.bytes, i1
      simulation.return
    }
    simulation.func private @value(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %signal: !ref {simulation.capture_kind = 2 : i32}) -> i1 <{entry_kind = 14 : i32, code_unit_id = 7 : i64}> attributes {schedule.observer_four_state = false, schedule.observer_width = 1 : i32} {
      %v = simulation.ref.load %signal : !ref -> i1
      simulation.return %v : i1
    }
  }
}
