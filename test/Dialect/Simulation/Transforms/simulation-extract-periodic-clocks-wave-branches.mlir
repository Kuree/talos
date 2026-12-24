// RUN: talos-opt %s --split-input-file --talos-sim-extract-periodic-clocks | FileCheck %s

// Both successors of a branch can be the same block, with different arguments.
// The assignments in front of the regular part of a clock then depend on the
// edge that was taken, which the block does not tell.

// #2 clk = 1; #2 clk = 0; then low for 5 and high for 4.
// CHECK-LABEL: simulation.design @true_then_false
// CHECK: simulation.func private @clock
// CHECK-DAG: %[[ZERO:.*]] = arith.constant false
// CHECK-DAG: %[[ONE:.*]] = arith.constant true
// CHECK-NOT: cf.cond_br
// CHECK: simulation.ref.store %[[ONE]]
// CHECK-NOT: cf.cond_br
// CHECK: simulation.ref.store %[[ZERO]]
// CHECK-NOT: cf.cond_br
// CHECK: arith.select
// CHECK-NOT: cf.cond_br
module {
  simulation.design @true_then_false {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "clock"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %ref = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %p = simulation.spawn @clock(%ctx, %ref) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
      %zero = arith.constant false
      %one = arith.constant true
      %i0 = arith.constant 0 : i32
      %i1 = arith.constant 1 : i32
      %i2 = arith.constant 2 : i32
      cf.br ^next(%i0 : i32)
    ^next(%i: i32):
      %more = arith.cmpi slt, %i, %i2 : i32
      cf.cond_br %more, ^wait, ^regular
    ^wait:
      %two = simulation.time.constant 2
      simulation.suspend.delay %two to ^choose
    ^choose:
      %first = arith.cmpi eq, %i, %i0 : i32
      cf.cond_br %first, ^set(%one : i1), ^set(%zero : i1)
    ^set(%value: i1):
      simulation.ref.store %value to %clock : i1, !simulation.ref<i1>
      %j = arith.addi %i, %i1 : i32
      cf.br ^next(%j : i32)
    ^regular:
      %a = simulation.time.constant 5
      simulation.suspend.delay %a to ^rise
    ^rise:
      simulation.ref.store %one to %clock : i1, !simulation.ref<i1>
      %b = simulation.time.constant 4
      simulation.suspend.delay %b to ^fall
    ^fall:
      simulation.ref.store %zero to %clock : i1, !simulation.ref<i1>
      cf.br ^regular
    }
  }
}

// -----

// #2 clk = 0; #2 clk = 1; with the high level last, the regular part starts at
// the first assignment that repeats.
// CHECK-LABEL: simulation.design @false_then_true
// CHECK: simulation.func private @clock
// CHECK-DAG: %[[ZERO:.*]] = arith.constant false
// CHECK-DAG: %[[ONE:.*]] = arith.constant true
// CHECK-NOT: cf.cond_br
// CHECK: simulation.ref.store %[[ZERO]]
// CHECK-NOT: cf.cond_br
// CHECK: simulation.ref.store %[[ONE]]
// CHECK-NOT: cf.cond_br
// CHECK: arith.select
// CHECK-NOT: cf.cond_br
module {
  simulation.design @false_then_true {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "clock"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %ref = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %p = simulation.spawn @clock(%ctx, %ref) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
      %zero = arith.constant false
      %one = arith.constant true
      %i0 = arith.constant 0 : i32
      %i1 = arith.constant 1 : i32
      %i2 = arith.constant 2 : i32
      cf.br ^next(%i0 : i32)
    ^next(%i: i32):
      %more = arith.cmpi slt, %i, %i2 : i32
      cf.cond_br %more, ^wait, ^regular
    ^wait:
      %two = simulation.time.constant 2
      simulation.suspend.delay %two to ^choose
    ^choose:
      %first = arith.cmpi ne, %i, %i0 : i32
      cf.cond_br %first, ^set(%one : i1), ^set(%zero : i1)
    ^set(%value: i1):
      simulation.ref.store %value to %clock : i1, !simulation.ref<i1>
      %j = arith.addi %i, %i1 : i32
      cf.br ^next(%j : i32)
    ^regular:
      %a = simulation.time.constant 4
      simulation.suspend.delay %a to ^rise
    ^rise:
      simulation.ref.store %zero to %clock : i1, !simulation.ref<i1>
      %b = simulation.time.constant 5
      simulation.suspend.delay %b to ^fall
    ^fall:
      simulation.ref.store %one to %clock : i1, !simulation.ref<i1>
      cf.br ^regular
    }
  }
}

// -----

// The level at the start selects the first edge, so the copy of one execution is
// not right for the other one. The process keeps its statements.
// CHECK-LABEL: simulation.design @start_level_decides
// CHECK: simulation.func private @clock
// CHECK: cf.cond_br
// CHECK: cf.cond_br %{{.*}}, ^[[SET:bb[0-9]+]](%{{.*}} : i1), ^[[SET]](%{{.*}} : i1)
// CHECK-NOT: arith.select
module {
  simulation.design @start_level_decides {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "clock"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %ref = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %p = simulation.spawn @clock(%ctx, %ref) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
      %zero = arith.constant false
      %one = arith.constant true
      %i0 = arith.constant 0 : i32
      %i1 = arith.constant 1 : i32
      %i2 = arith.constant 2 : i32
      cf.br ^next(%i0 : i32)
    ^next(%i: i32):
      %more = arith.cmpi slt, %i, %i2 : i32
      cf.cond_br %more, ^wait, ^regular
    ^wait:
      %two = simulation.time.constant 2
      simulation.suspend.delay %two to ^choose
    ^choose:
      %level = simulation.ref.load %clock : !simulation.ref<i1> -> i1
      %second = arith.cmpi ne, %i, %i0 : i32
      %first = arith.ori %second, %level : i1
      cf.cond_br %first, ^set(%zero : i1), ^set(%one : i1)
    ^set(%value: i1):
      simulation.ref.store %value to %clock : i1, !simulation.ref<i1>
      %j = arith.addi %i, %i1 : i32
      cf.br ^next(%j : i32)
    ^regular:
      %a = simulation.time.constant 5
      simulation.suspend.delay %a to ^rise
    ^rise:
      simulation.ref.store %one to %clock : i1, !simulation.ref<i1>
      %b = simulation.time.constant 4
      simulation.suspend.delay %b to ^fall
    ^fall:
      simulation.ref.store %zero to %clock : i1, !simulation.ref<i1>
      cf.br ^regular
    }
  }
}
