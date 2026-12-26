// RUN: talos-opt %s --pass-pipeline='builtin.module(test-talos-set-module-attributes{attrs="{native.check_wakeups}"},simulation.design(talos-sim-build-compute-graph,talos-sim-materialize-compute-fusion))' | FileCheck %s --check-prefix=CHECKED
// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-materialize-compute-fusion))' | FileCheck %s --implicit-check-not=schedule.nba.merge_exempt

// Several updates of a variable by <= may become one without a record of the
// values between them if no process can show the difference (IEEE 1800-2023
// 4.6(b), 9.4.2). --debug-check-wakeups gets the list of such variables that
// are watched all the same:
// - 1 gets one update in a time slot, so nothing lies between.
// - 3 is only watched by a copy, which a further run doesn't change.
// - 2 is watched by a copy, too, and by a process that counts the changes, so
//   it isn't in the list.
// CHECKED-LABEL: simulation.design @exempt
// CHECKED-SAME: schedule.nba.change_watched = array<i64: 2>
// CHECKED-SAME: schedule.nba.merge_exempt = array<i64: 1, 3>
// CHECK-LABEL: simulation.design @exempt
// CHECK-SAME: schedule.nba.change_watched = array<i64: 2>

!bit = !simulation.ref<i1>
!int = !simulation.ref<i32>
module {
  simulation.design @exempt {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.storage.decl 3 in 0 : i1 design
    simulation.storage.decl 4 in 0 : i1 design
    simulation.storage.decl 5 in 0 : i1 design
    simulation.storage.decl 6 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "toggle"
    simulation.code_unit.decl 3 in 0 always hierarchy "once"
    simulation.code_unit.decl 4 in 0 always hierarchy "twice"
    simulation.code_unit.decl 5 in 0 always_comb hierarchy "copy_r"
    simulation.code_unit.decl 6 in 0 always hierarchy "count"
    simulation.code_unit.decl 7 in 0 always_comb hierarchy "copy_s"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !bit
      %q = simulation.context.storage %ctx[1] : !bit
      %r = simulation.context.storage %ctx[2] : !bit
      %s = simulation.context.storage %ctx[3] : !bit
      %y = simulation.context.storage %ctx[4] : !bit
      %z = simulation.context.storage %ctx[5] : !bit
      %n = simulation.context.storage %ctx[6] : !int
      %p0 = simulation.spawn @toggle(%ctx, %clk) : !simulation.context, !bit -> !simulation.process
      %p1 = simulation.spawn @once(%ctx, %clk, %q) : !simulation.context, !bit, !bit -> !simulation.process
      %p2 = simulation.spawn @twice(%ctx, %clk, %r, %s) : !simulation.context, !bit, !bit, !bit -> !simulation.process
      %p3 = simulation.spawn @copy_r(%ctx, %r, %y) : !simulation.context, !bit, !bit -> !simulation.process
      %p4 = simulation.spawn @copy_s(%ctx, %s, %z) : !simulation.context, !bit, !bit -> !simulation.process
      %p5 = simulation.spawn @count(%ctx, %q, %r, %n) : !simulation.context, !bit, !bit, !int -> !simulation.process
      simulation.return
    }
    simulation.func private @toggle(%arg0: !simulation.context {simulation.capture_kind = 0 : i32}, %arg1: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      %true = arith.constant true
      %0 = simulation.time.constant 5
      cf.br ^bb1
    ^bb1:
      %1 = simulation.time.constant 5
      simulation.suspend.delay %1 to ^bb2
    ^bb2:
      %2 = simulation.ref.load %arg1 : !bit -> i1
      %true_0 = arith.constant true
      %3 = arith.xori %2, %true_0 : i1
      simulation.ref.store %3 to %arg1 : i1, !bit
      cf.br ^bb1
    }
    simulation.func private @once(%arg0: !simulation.context {simulation.capture_kind = 0 : i32}, %arg1: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %arg2: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      %true = arith.constant true
      cf.br ^bb1
    ^bb1:
      simulation.suspend.edge posedge %arg1 to ^bb2 : !bit
    ^bb2:
      %0 = simulation.ref.load %arg2 : !bit -> i1
      %true_0 = arith.constant true
      %1 = arith.xori %0, %true_0 : i1
      simulation.nba.enqueue %1 to %arg2 : (i1, !bit) -> ()
      cf.br ^bb1
    }
    simulation.func private @twice(%arg0: !simulation.context {simulation.capture_kind = 0 : i32}, %arg1: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %arg2: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %arg3: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      %false = arith.constant false
      %true = arith.constant true
      cf.br ^bb1
    ^bb1:
      simulation.suspend.edge posedge %arg1 to ^bb2 : !bit
    ^bb2:
      %true_0 = arith.constant true
      simulation.nba.enqueue %true_0 to %arg2 : (i1, !bit) -> ()
      %false_1 = arith.constant false
      simulation.nba.enqueue %false_1 to %arg2 : (i1, !bit) -> ()
      %true_2 = arith.constant true
      simulation.nba.enqueue %true_2 to %arg3 : (i1, !bit) -> ()
      %false_3 = arith.constant false
      simulation.nba.enqueue %false_3 to %arg3 : (i1, !bit) -> ()
      cf.br ^bb1
    }
    simulation.func private @copy_r(%arg0: !simulation.context {simulation.capture_kind = 0 : i32}, %arg1: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %arg2: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64}) <{entry_kind = 4 : i32, code_unit_id = 5 : i64}> {
      cf.br ^bb1
    ^bb1:
      %0 = simulation.ref.load %arg1 : !bit -> i1
      simulation.ref.store %0 to %arg2 {simulation.continuous_store} : i1, !bit
      simulation.suspend.change %arg1 to ^bb1 : !bit
    }
    simulation.func private @copy_s(%arg0: !simulation.context {simulation.capture_kind = 0 : i32}, %arg1: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}, %arg2: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 5 : i64}) <{entry_kind = 4 : i32, code_unit_id = 7 : i64}> {
      cf.br ^bb1
    ^bb1:
      %0 = simulation.ref.load %arg1 : !bit -> i1
      simulation.ref.store %0 to %arg2 {simulation.continuous_store} : i1, !bit
      simulation.suspend.change %arg1 to ^bb1 : !bit
    }
    simulation.func private @count(%arg0: !simulation.context {simulation.capture_kind = 0 : i32}, %arg1: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %arg2: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %arg3: !int {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 6 : i64}) <{entry_kind = 3 : i32, code_unit_id = 6 : i64}> {
      %c1_i32 = arith.constant 1 : i32
      cf.br ^bb1
    ^bb1:
      simulation.suspend.any %arg1, %arg2 edges [0, 0] to ^bb2 : !bit, !bit
    ^bb2:
      %0 = simulation.ref.load %arg3 : !int -> i32
      %c1_i32_0 = arith.constant 1 : i32
      %1 = arith.addi %0, %c1_i32_0 : i32
      simulation.ref.store %1 to %arg3 : i32, !int
      cf.br ^bb1
    }
  }
}

