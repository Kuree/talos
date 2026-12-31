// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' | FileCheck %s --check-prefix=GRAPH
// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-fuse-clocked-kernels{defer=false}))' | FileCheck %s --check-prefix=IMMEDIATE
// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-fuse-clocked-kernels{defer=true}))' | FileCheck %s --check-prefix=DEFER
// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-specialize-static-state-nba))' | FileCheck %s --check-prefix=NBA

// IEEE 1800-2023 4.4.2, 10.4.2, 30.4.3, 30.5: a procedural specify-path store
// writes its storage destination and may mature in a later time step. The
// compute graph must record that deferred storage write so clocked-kernel
// fusion keeps an NBA whose root a watcher of the delayed output may read.

!bit = !simulation.logic<1>
!bitref = !simulation.ref<!bit>
!clkref = !simulation.ref<i1>
!intref = !simulation.ref<i32>
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  schedule.native_scheduler = 1 : i32
} {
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
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "clk_nba"
    simulation.code_unit.decl 4 in 0 initial hierarchy "trigger"
    simulation.code_unit.decl 5 in 0 always hierarchy "path_writer"
    simulation.code_unit.decl 6 in 0 initial hierarchy "watcher"

    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !clkref
      %trig = simulation.context.storage %ctx[1] : !clkref
      %y = simulation.context.storage %ctx[2] : !bitref
      simulation.timing_path.procedural.register %ctx, %y inputs(%trig) site 2 <{
        condition_group = 0 : i32, condition_kind = 0 : i32,
        delays = array<i64: 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2>,
        edge_identifier = 0 : i32, edge_sensitive = false, full = true,
        input_lows = array<i64: 0>, input_lsbs = array<i64: 0>,
        input_widths = array<i64: 1>, output_low = 0 : i64,
        output_root_width = 1 : i64, output_width = 1 : i64,
        pulse_error = array<i64: 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2>,
        pulse_reject = array<i64: 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2>
      }> : !bitref, !clkref
      %b = simulation.context.storage %ctx[3] : !intref
      %seen = simulation.context.storage %ctx[4] : !intref
      %p0 = simulation.spawn @clock(%ctx, %clk) : !simulation.context, !clkref -> !simulation.process
      %p1 = simulation.spawn @clk_nba(%ctx, %clk, %b) : !simulation.context, !clkref, !intref -> !simulation.process
      %p2 = simulation.spawn @trigger(%ctx, %trig) : !simulation.context, !clkref -> !simulation.process
      %p3 = simulation.spawn @path_writer(%ctx, %trig, %y) : !simulation.context, !clkref, !bitref -> !simulation.process
      %p4 = simulation.spawn @watcher(%ctx, %y, %b, %seen) : !simulation.context, !bitref, !intref, !intref -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !clkref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      %delay = simulation.time.constant 5
      %true = arith.constant true
      cf.br ^wait
    ^wait:
      simulation.suspend.delay %delay to ^toggle
    ^toggle:
      %cur = simulation.ref.load %clk : !clkref -> i1
      %next = arith.xori %cur, %true : i1
      simulation.ref.store %next to %clk : i1, !clkref
      cf.br ^wait
    }
    simulation.func private @clk_nba(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !clkref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %b: !intref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      %one = arith.constant 1 : i32
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !clkref
    ^body:
      simulation.nba.enqueue %one to %b : (i32, !intref) -> ()
      cf.br ^wait
    }
    simulation.func private @trigger(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %trig: !clkref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 1 : i32, code_unit_id = 4 : i64}> {
      %delay = simulation.time.constant 3
      %true = arith.constant true
      simulation.suspend.delay %delay to ^fire
    ^fire:
      simulation.ref.store %true to %trig : i1, !clkref
      simulation.return
    }
    simulation.func private @path_writer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %trig: !clkref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %y: !bitref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 3 : i32, code_unit_id = 5 : i64}> {
      %one = simulation.logic.constant true, false : !bit
      %mask = arith.constant true
      %delay = simulation.time.constant 2
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %trig to ^body : !clkref
    ^body:
      simulation.ref.store_procedural_path %one to %y site 2 nonblocking = false : !bitref, !bit
      cf.br ^wait
    }
    simulation.func private @watcher(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %y: !bitref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %b: !intref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}, %seen: !intref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64}) <{entry_kind = 1 : i32, code_unit_id = 6 : i64}> {
      simulation.suspend.edge posedge %y to ^body : !bitref
    ^body:
      %v = simulation.ref.load %b : !intref -> i32
      simulation.ref.store %v to %seen : i32, !intref
      simulation.return
    }
  }
}

// -----

// A root written by both an ordinary NBA and a nonblocking path store
// must remain on the ordered runtime NBA queue rather than a static NBA
// accumulator (IEEE 1800-2023 4.6(b), 10.4.2).

!bit = !simulation.logic<1>
!bitref = !simulation.ref<!bit>
!clkref = !simulation.ref<i1>
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  schedule.native_scheduler = 1 : i32
} {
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
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "plain_nba"
    simulation.code_unit.decl 3 in 0 always hierarchy "path_nba"

    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !clkref
      %y = simulation.context.storage %ctx[1] : !bitref
      %p0 = simulation.spawn @plain_nba(%ctx, %clk, %y) : !simulation.context, !clkref, !bitref -> !simulation.process
      %p1 = simulation.spawn @path_nba(%ctx, %clk, %y) : !simulation.context, !clkref, !bitref -> !simulation.process
      simulation.return
    }
    simulation.func private @plain_nba(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !clkref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %y: !bitref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      %zero = simulation.logic.constant false, false : !bit
      cf.br ^wait
    ^wait:
      simulation.suspend.edge negedge %clk to ^body : !clkref
    ^body:
      simulation.nba.enqueue %zero to %y : (!bit, !bitref) -> ()
      cf.br ^wait
    }
    simulation.func private @path_nba(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !clkref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %y: !bitref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      %one = simulation.logic.constant true, false : !bit
      %mask = arith.constant true
      %delay = simulation.time.constant 2
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !clkref
    ^body:
      simulation.ref.store_procedural_path %one to %y site 1 nonblocking = true : !bitref, !bit
      cf.br ^wait
    }
  }
}
