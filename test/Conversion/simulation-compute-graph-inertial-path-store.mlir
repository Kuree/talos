// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' | FileCheck %s --check-prefix=GRAPH
// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-fuse-clocked-kernels{defer=false}))' | FileCheck %s --check-prefix=IMMEDIATE
// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-fuse-clocked-kernels{defer=true}))' | FileCheck %s --check-prefix=DEFER
// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-specialize-static-state-nba))' | FileCheck %s --check-prefix=NBA

// IEEE 1800-2023 4.4.2, 10.4.2, 30.4.3, 30.5: a procedural specify-path store
// records a deferred storage write in the compute graph so clocked-kernel
// fusion keeps an NBA whose root a watcher of the delayed output may read.

!c = !simulation.context
!bit = !simulation.logic<1>
!r1 = !simulation.ref<i1>
!rl1 = !simulation.ref<!bit>
!r32 = !simulation.ref<i32>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu", schedule.native_scheduler = 1 : i32} {
  // GRAPH-LABEL: simulation.design @path_order
  // GRAPH: function = @path_writer, block = 2,
  // GRAPH-SAME: #schedule.effect<effect = write, resource = storage, target = descriptor, descriptor = 2, formal = 0, low = 0, width = 1, dynamic = false, deferred = true, trigger = none>
  // IMMEDIATE-LABEL: simulation.design @path_order
  // IMMEDIATE-NOT: @__talos_clocked_
  // IMMEDIATE: simulation.nba.enqueue %{{.*}} to %{{.*}} : (i32, !simulation.ref<i32>) -> ()
  // DEFER-LABEL: simulation.design @path_order
  // DEFER: simulation.func private @__talos_clocked_
  // DEFER: simulation.suspend.edge posedge %{{.*}} to ^bb2 <{resume_region = 3 : i32,
  // NBA-LABEL: simulation.design @path_order
  simulation.design @path_order {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : !bit design
    simulation.storage.decl 3 in 0 : i32 design
    simulation.storage.decl 4 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "r"
    simulation.code_unit.decl 2 in 0 always hierarchy "c"
    simulation.code_unit.decl 3 in 0 always hierarchy "n"
    simulation.code_unit.decl 4 in 0 initial hierarchy "t"
    simulation.code_unit.decl 5 in 0 always hierarchy "p"
    simulation.code_unit.decl 6 in 0 initial hierarchy "w"
    simulation.func @root(%c: !c {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %clk = simulation.context.storage %c[0] : !r1
      %trig = simulation.context.storage %c[1] : !r1
      %y = simulation.context.storage %c[2] : !rl1
      simulation.timing_path.procedural.register %c, %y inputs(%trig) site 2 <{condition_group = 0 : i32, condition_kind = 0 : i32, delays = array<i64: 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2>, edge_identifier = 0 : i32, edge_sensitive = false, full = true, input_lows = array<i64: 0>, input_lsbs = array<i64: 0>, input_widths = array<i64: 1>, output_low = 0 : i64, output_root_width = 1 : i64, output_width = 1 : i64, pulse_error = array<i64: 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2>, pulse_reject = array<i64: 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2>}> : !rl1, !r1
      %b = simulation.context.storage %c[3] : !r32
      %s = simulation.context.storage %c[4] : !r32
      %p0 = simulation.spawn @clock(%c, %clk) : !c, !r1 -> !simulation.process
      %p1 = simulation.spawn @clk_nba(%c, %clk, %b) : !c, !r1, !r32 -> !simulation.process
      %p2 = simulation.spawn @trigger(%c, %trig) : !c, !r1 -> !simulation.process
      %p3 = simulation.spawn @path_writer(%c, %trig, %y) : !c, !r1, !rl1 -> !simulation.process
      %p4 = simulation.spawn @watcher(%c, %y, %b, %s) : !c, !rl1, !r32, !r32 -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(%c: !c {simulation.capture_kind = 0 : i32}, %clk: !r1 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{code_unit_id = 2 : i64, entry_kind = 3 : i32}> {
      %d = simulation.time.constant 5
      %t = arith.constant true
      cf.br ^w
    ^w:
      simulation.suspend.delay %d to ^g
    ^g:
      %cur = simulation.ref.load %clk : !r1 -> i1
      %nxt = arith.xori %cur, %t : i1
      simulation.ref.store %nxt to %clk : i1, !r1
      cf.br ^w
    }
    simulation.func private @clk_nba(%c: !c {simulation.capture_kind = 0 : i32}, %clk: !r1 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %b: !r32 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{code_unit_id = 3 : i64, entry_kind = 3 : i32}> {
      %k = arith.constant 1 : i32
      cf.br ^w
    ^w:
      simulation.suspend.edge posedge %clk to ^b : !r1
    ^b:
      simulation.nba.enqueue %k to %b : (i32, !r32) -> ()
      cf.br ^w
    }
    simulation.func private @trigger(%c: !c {simulation.capture_kind = 0 : i32}, %trig: !r1 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{code_unit_id = 4 : i64, entry_kind = 1 : i32}> {
      %d = simulation.time.constant 3
      %t = arith.constant true
      simulation.suspend.delay %d to ^f
    ^f:
      simulation.ref.store %t to %trig : i1, !r1
      simulation.return
    }
    simulation.func private @path_writer(%c: !c {simulation.capture_kind = 0 : i32}, %trig: !r1 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %y: !rl1 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{code_unit_id = 5 : i64, entry_kind = 3 : i32}> {
      %one = simulation.logic.constant true, false : !bit
      cf.br ^w
    ^w:
      simulation.suspend.edge posedge %trig to ^b : !r1
    ^b:
      simulation.ref.store_procedural_path %one to %y site 2 nonblocking = false : !rl1, !bit
      cf.br ^w
    }
    simulation.func private @watcher(%c: !c {simulation.capture_kind = 0 : i32}, %y: !rl1 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %b: !r32 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}, %s: !r32 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64}) <{code_unit_id = 6 : i64, entry_kind = 1 : i32}> {
      simulation.suspend.edge posedge %y to ^b : !rl1
    ^b:
      %v = simulation.ref.load %b : !r32 -> i32
      simulation.ref.store %v to %s : i32, !r32
      simulation.return
    }
  }
}

// -----

// A root written by both an ordinary NBA and a nonblocking path store stays on
// the ordered runtime NBA queue rather than a static accumulator (4.6(b), 10.4.2).
!c = !simulation.context
!bit = !simulation.logic<1>
!r1 = !simulation.ref<i1>
!rl1 = !simulation.ref<!bit>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu", schedule.native_scheduler = 1 : i32} {
  // GRAPH-LABEL: simulation.design @mixed_path_nba
  // IMMEDIATE-LABEL: simulation.design @mixed_path_nba
  // DEFER-LABEL: simulation.design @mixed_path_nba
  // NBA-LABEL: simulation.design @mixed_path_nba
  // NBA: static_specialization = #schedule.static_specialization<
  // NBA-SAME: nbaRoots = []
  simulation.design @mixed_path_nba {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : !bit design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "r"
    simulation.code_unit.decl 2 in 0 always hierarchy "p"
    simulation.code_unit.decl 3 in 0 always hierarchy "q"
    simulation.func @root(%c: !c {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %clk = simulation.context.storage %c[0] : !r1
      %y = simulation.context.storage %c[1] : !rl1
      %p0 = simulation.spawn @plain_nba(%c, %clk, %y) : !c, !r1, !rl1 -> !simulation.process
      %p1 = simulation.spawn @path_nba(%c, %clk, %y) : !c, !r1, !rl1 -> !simulation.process
      simulation.return
    }
    simulation.func private @plain_nba(%c: !c {simulation.capture_kind = 0 : i32}, %clk: !r1 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %y: !rl1 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{code_unit_id = 2 : i64, entry_kind = 3 : i32}> {
      %z = simulation.logic.constant false, false : !bit
      cf.br ^w
    ^w:
      simulation.suspend.edge negedge %clk to ^b : !r1
    ^b:
      simulation.nba.enqueue %z to %y : (!bit, !rl1) -> ()
      cf.br ^w
    }
    simulation.func private @path_nba(%c: !c {simulation.capture_kind = 0 : i32}, %clk: !r1 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %y: !rl1 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{code_unit_id = 3 : i64, entry_kind = 3 : i32}> {
      %one = simulation.logic.constant true, false : !bit
      cf.br ^w
    ^w:
      simulation.suspend.edge posedge %clk to ^b : !r1
    ^b:
      simulation.ref.store_procedural_path %one to %y site 1 nonblocking = true : !rl1, !bit
      cf.br ^w
    }
  }
}
