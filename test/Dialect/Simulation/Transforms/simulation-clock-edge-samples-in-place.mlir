// RUN: talos-opt %s --talos-sim-extract-periodic-clocks='vpi=off' | FileCheck %s
// RUN: talos-opt %s --talos-sim-extract-periodic-clocks='vpi=full' | FileCheck %s --check-prefix=FULL

// A procedure that only a periodic clock starts runs before the first NBA
// region of the time step. A variable that only nonblocking assignments write
// still has its sampled value then (IEEE 1800-2023 4.4.2.4, 16.5.1). A variable
// that a blocking assignment writes needs the snapshot, and so does each one if
// the procedure runs after the NBA region or a VPI application can write.
// CHECK-LABEL: simulation.func private @active
// CHECK-DAG: simulation.ref.load %arg2
// CHECK-DAG: simulation.assert.sampled_read %arg0 from %arg3
// CHECK-NOT: simulation.assert.sampled_read %arg0 from %arg2
// CHECK-LABEL: simulation.func private @observed
// CHECK: simulation.assert.sampled_read %arg0 from %arg2
// FULL-LABEL: simulation.func private @active
// FULL-DAG: simulation.assert.sampled_read %arg0 from %arg2
// FULL-DAG: simulation.assert.sampled_read %arg0 from %arg3
!bit = !simulation.ref<i1>
!row = !simulation.unpacked_array<0 : 8 x i32>
!ref = !simulation.ref<!row>
module {
  simulation.design @samples {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : !row design
    simulation.storage.decl 2 in 0 : !row design
    simulation.storage.decl 3 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "active"
    simulation.code_unit.decl 4 in 0 always hierarchy "observed"
    simulation.code_unit.decl 5 in 0 always hierarchy "writer"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !bit
      %a = simulation.context.storage %ctx[1] : !ref
      %b = simulation.context.storage %ctx[2] : !ref
      %y = simulation.context.storage %ctx[3] : !bit
      %p0 = simulation.spawn @clock(%ctx, %clk) : !simulation.context, !bit -> !simulation.process
      %p1 = simulation.spawn @active(%ctx, %clk, %a, %b, %y) : !simulation.context, !bit, !ref, !ref, !bit -> !simulation.process
      %p2 = simulation.spawn @observed(%ctx, %clk, %a, %b, %y) : !simulation.context, !bit, !ref, !ref, !bit -> !simulation.process
      %p3 = simulation.spawn @writer(%ctx, %clk, %a, %b) : !simulation.context, !bit, !ref, !ref -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 5
      simulation.suspend.delay %delay to ^toggle
    ^toggle:
      %true = arith.constant true
      %old = simulation.ref.load %clk : !bit -> i1
      %next = arith.xori %old, %true : i1
      simulation.ref.store %next to %clk : i1, !bit
      cf.br ^wait
    }
    simulation.func private @active(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %a: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %b: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %y: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !bit
    ^body:
      %0 = simulation.assert.sampled_read %ctx from %a : (!simulation.context, !ref) -> !row
      %1 = simulation.assert.sampled_read %ctx from %b : (!simulation.context, !ref) -> !row
      %x = simulation.aggregate.extract %0[8] : (!row) -> i32
      %z = simulation.aggregate.extract %1[8] : (!row) -> i32
      %2 = arith.cmpi eq, %x, %z : i32
      simulation.nba.enqueue %2 to %y : (i1, !bit) -> ()
      cf.br ^wait
    }
    simulation.func private @observed(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %a: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %b: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %y: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{entry_kind = 3 : i32, home_region = 8 : i32, code_unit_id = 4 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body <{resume_region = 8 : i32}> : !bit
    ^body:
      %0 = simulation.assert.sampled_read %ctx from %a : (!simulation.context, !ref) -> !row
      %1 = simulation.assert.sampled_read %ctx from %b : (!simulation.context, !ref) -> !row
      %x = simulation.aggregate.extract %0[8] : (!row) -> i32
      %z = simulation.aggregate.extract %1[8] : (!row) -> i32
      %2 = arith.cmpi eq, %x, %z : i32
      simulation.nba.enqueue %2 to %y : (i1, !bit) -> ()
      cf.br ^wait
    }
    simulation.func private @writer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %a: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %b: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 3 : i32, code_unit_id = 5 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !bit
    ^body:
      %one = arith.constant 1 : i32
      %a0 = simulation.ref.subelement %a[[0]] : !ref -> !simulation.ref<i32>
      %b0 = simulation.ref.subelement %b[[0]] : !ref -> !simulation.ref<i32>
      simulation.nba.enqueue %one to %a0 : (i32, !simulation.ref<i32>) -> ()
      simulation.ref.store %one to %b0 : i32, !simulation.ref<i32>
      cf.br ^wait
    }
  }
}
