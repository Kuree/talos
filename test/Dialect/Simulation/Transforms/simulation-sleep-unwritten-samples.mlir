// RUN: talos-opt %s --talos-sim-extract-periodic-clocks='vpi=full' | FileCheck %s
// RUN: talos-opt %s --talos-sim-extract-periodic-clocks | FileCheck %s --check-prefix=OFF

// Only a VPI client can write %a (IEEE 1800-2023 38.34). A clock edge changes
// its history only after such a write (16.9.3), so the other edges assign
// nothing. Its published copy waits for a change of %a, and then for the next
// time step (16.5.1), instead of each step. %b has a writer in the design, so
// its history stays as it is.
// CHECK-NOT: simulation.time_step.notify %
// CHECK-LABEL: simulation.func private @history_a
// CHECK: ^[[EDGE:bb[0-9]+]]:
// CHECK-NEXT: simulation.suspend.edge posedge %arg1 to ^[[TICK:bb[0-9]+]]
// CHECK: ^[[TICK]]:
// CHECK-DAG: %[[NEXT:.+]] = simulation.assert.sampled_read %arg0 from %arg2
// CHECK-DAG: %[[KEPT:.+]] = simulation.ref.load %arg3
// CHECK: %[[MOVES:.+]] = arith.cmpi ne, %[[KEPT]], %[[NEXT]]
// CHECK: cf.cond_br %[[MOVES]], ^[[UPDATE:bb[0-9]+]], ^[[EDGE]]
// CHECK: ^[[UPDATE]]:
// CHECK: simulation.nba.enqueue %{{.+}} to %arg3
// CHECK-LABEL: simulation.func private @history_b
// CHECK-NOT: cf.cond_br
// CHECK-LABEL: simulation.func private @publish
// CHECK: simulation.suspend.any
// CHECK-SAME: %arg1, %arg2
// CHECK: simulation.ref.store %{{.+}} to %arg3
// CHECK-DAG: %[[SAMPLED:.+]] = simulation.assert.sampled_read %arg0 from %arg2
// CHECK-DAG: %[[NOW:.+]] = simulation.ref.load %arg2
// CHECK: %[[UNSETTLED:.+]] = arith.cmpi ne, %[[NOW]], %[[SAMPLED]]
// CHECK: cf.cond_br %[[UNSETTLED]], ^[[ASK:bb[0-9]+]], ^{{.+}}
// CHECK: ^[[ASK]]:
// CHECK: simulation.time_step.notify once %arg1
// Without VPI nothing reads the copy, and no client can write %a.
// OFF-NOT: simulation.time_step.notify
// OFF-LABEL: simulation.func private @history_a
// OFF-NOT: cf.cond_br
// OFF: simulation.nba.enqueue
// OFF-NOT: simulation.time_step.notify

!bit = !simulation.ref<i1>
!ref = !simulation.ref<i32>
module {
  simulation.design @unwritten {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i32 design
    simulation.storage.decl 2 in 0 : i32 design
    simulation.storage.decl 3 in 0 : i32 design
    simulation.storage.decl 4 in 0 : i32 design
    simulation.storage.decl 5 in 0 : i32 design
    simulation.storage.decl 6 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "history_a" <{internal}>
    simulation.code_unit.decl 3 in 0 always hierarchy "history_b" <{internal}>
    simulation.code_unit.decl 4 in 0 always hierarchy "publish" <{internal}>
    simulation.code_unit.decl 5 in 0 always hierarchy "writer"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !bit
      %a = simulation.context.storage %ctx[1] : !ref
      %b = simulation.context.storage %ctx[2] : !ref
      %ra = simulation.context.storage %ctx[3] : !ref
      %rb = simulation.context.storage %ctx[4] : !ref
      %copy = simulation.context.storage %ctx[5] : !ref
      %step = simulation.context.storage %ctx[6] : !bit
      %seven = arith.constant 7 : i32
      simulation.ref.store %seven to %a : i32, !ref
      simulation.time_step.notify %step : !bit
      %p0 = simulation.spawn @history_a(%ctx, %clk, %a, %ra) : !simulation.context, !bit, !ref, !ref -> !simulation.process
      %p1 = simulation.spawn @history_b(%ctx, %clk, %b, %rb) : !simulation.context, !bit, !ref, !ref -> !simulation.process
      %p2 = simulation.spawn @publish(%ctx, %step, %a, %copy) : !simulation.context, !bit, !ref, !ref -> !simulation.process
      %p3 = simulation.spawn @writer(%ctx, %clk, %b) : !simulation.context, !bit, !ref -> !simulation.process
      simulation.return
    }
    simulation.func private @history_a(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %a: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %r: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64, internal}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^tick : !bit
    ^tick:
      %v = simulation.assert.sampled_read %ctx from %a : (!simulation.context, !ref) -> i32
      simulation.nba.enqueue %v to %r : (i32, !ref) -> ()
      cf.br ^wait
    }
    simulation.func private @history_b(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %b: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %r: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64, internal}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^tick : !bit
    ^tick:
      %v = simulation.assert.sampled_read %ctx from %b : (!simulation.context, !ref) -> i32
      simulation.nba.enqueue %v to %r : (i32, !ref) -> ()
      cf.br ^wait
    }
    simulation.func private @publish(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %step: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 6 : i64}, %a: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %copy: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 5 : i64}) <{entry_kind = 3 : i32, code_unit_id = 4 : i64, internal}> attributes {simulation.clocking_edge_sampler} {
      cf.br ^wait
    ^wait:
      simulation.suspend.change %step to ^publish : !bit
    ^publish:
      %v = simulation.assert.sampled_read %ctx from %a : (!simulation.context, !ref) -> i32
      %old = simulation.ref.load %copy : !ref -> i32
      %differs = arith.cmpi ne, %v, %old : i32
      cf.cond_br %differs, ^store, ^wait
    ^store:
      simulation.ref.store %v to %copy : i32, !ref
      cf.br ^wait
    }
    simulation.func private @writer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %b: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 3 : i32, code_unit_id = 5 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !bit
    ^body:
      %one = arith.constant 1 : i32
      %old = simulation.ref.load %b : !ref -> i32
      %new = arith.addi %old, %one : i32
      simulation.nba.enqueue %new to %b : (i32, !ref) -> ()
      cf.br ^wait
    }
  }
}
