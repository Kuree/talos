// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-materialize-compute-fusion{interleave-rearms=true},talos-sim-build-compute-graph,talos-sim-materialize-compute-fusion,talos-sim-build-compute-graph))' | FileCheck %s
// RUN: talos-opt %s --pass-pipeline='builtin.module(test-talos-edit-attributes{has=test.guard set={value = 7 : i8}},simulation.design(talos-sim-build-compute-graph,talos-sim-materialize-compute-fusion{interleave-rearms=true},talos-sim-build-compute-graph,talos-sim-materialize-compute-fusion,talos-sim-build-compute-graph))' | FileCheck %s --check-prefix=NEVER
// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-materialize-compute-fusion{interleave-rearms=true},talos-sim-build-compute-graph,talos-sim-materialize-compute-fusion,talos-sim-build-compute-graph),prepare-native-schedule-inputs,schedule-plan-native-state,prepare-native-process-frames)' -o /dev/null 2>&1 | FileCheck %s --check-prefix=RANK

// The only values of x are zero and five. Changing the comparison in
// @b to seven makes its second store unreachable. Keep the body intact.
// NEVER-LABEL: simulation.design @defaults
// NEVER-NOT: schedule.exchange_countdown
// NEVER-LABEL: simulation.func @b(
// NEVER: simulation.ref.store
// NEVER: arith.cmpi eq
// NEVER: simulation.ref.store
// NEVER-NOT: simulation.scheduler.cohort
// NEVER: simulation.suspend.any

// The source filter makes the initial and resumed paths different. Rank
// the evaluator by its own accesses without making it repeatable.
// RANK: talos repeatable activations: 0
// RANK: talos ranked activation: b valid=1 complete=1 inputs=1

// Each default can wake the other block, and no order of the two that ends
// this for every value is known. Within one Active iteration a block can
// wait to rearm until after the writes (IEEE 1800-2023 4.4.2, 4.7, 9.4.2).
// The source process of @b checks for this on repeated inputs. It keeps its
// place in the clock loop without suspending.
// CHECK-LABEL: simulation.func @a(
// CHECK-NOT: simulation.suspend.delay
// CHECK: simulation.storage.decl 6 in 0 : i32 {{.*}}schedule.exchange_countdown = 7
// CHECK-LABEL: simulation.func @b(
// CHECK-NOT: simulation.suspend.delay
// CHECK: cf.cond_br %{{.*}} weights([1, 1024]), ^[[COMPARE:bb[0-9]+]], ^[[BODY:bb[0-9]+]]
// CHECK: ^[[COMPARE]]:
// CHECK: cf.cond_br %{{.*}}, ^[[SAME:bb[0-9]+]], ^{{bb[0-9]+}}
// CHECK: ^[[SAME]]:
// The count stops, so that the state of the design can repeat.
// CHECK: %[[MOST:.*]] = arith.constant 5 : i32
// CHECK: %[[COUNT:.*]] = arith.minui %{{.*}}, %[[MOST]] : i32
// CHECK: simulation.ref.store %[[COUNT]]
// CHECK: cf.cond_br %{{.*}}, ^[[CHECK:bb[0-9]+]], ^[[BODY]]
// CHECK: ^[[CHECK]]:
// CHECK: simulation.scheduler.cohort
// CHECK: cf.cond_br %{{.*}}, ^[[PASS:bb[0-9]+]], ^[[BODY]]
// CHECK: ^[[PASS]]:
// CHECK: cf.br ^[[REARM:bb[0-9]+]]
// CHECK: ^[[REARM]]:
// CHECK-NOT: cf.
// CHECK: simulation.suspend.any

// The eval body has no filter: the generated coordinator settles an exchange.
// CHECK-LABEL: simulation.func private @b.__talos_eval_body_0(
// CHECK: %[[REPEATED:.*]] = simulation.context.storage %arg0[7]
// CHECK: simulation.ref.store {{.*}} to %[[REPEATED]]
// CHECK-NOT: cf.cond_br %{{.*}} weights
// CHECK-NOT: simulation.scheduler.cohort
// CHECK: cf.cond_br
// CHECK-NOT: cf.cond_br
// CHECK: }
!bit = !simulation.ref<i1>
!ref = !simulation.ref<i8>
module attributes {native.debug_timing, native.closed_executable, schedule.native_scheduler = 3 : i32, llvm.data_layout = "e-i64:64"} {
  simulation.design @defaults {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.storage.decl 3 in 0 : i1 design
    simulation.storage.decl 4 in 0 : i8 design
    simulation.storage.decl 5 in 0 : i8 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "top.a"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "top.b"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %a = simulation.spawn @a(%ctx) : !simulation.context -> !simulation.process
      %b = simulation.spawn @b(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @a(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %x = simulation.context.storage %ctx[0] : !ref
      %y = simulation.context.storage %ctx[1] : !ref
      %g = simulation.context.storage %ctx[2] : !bit
      %s = simulation.context.storage %ctx[3] : !bit
      %out = simulation.context.storage %ctx[4] : !ref
      %base = simulation.context.storage %ctx[5] : !ref
      %on = arith.constant 5 : i8
      cf.br ^body
    ^body:
      %early = simulation.ref.load %g : !bit -> i1
      %off = simulation.ref.load %base : !ref -> i8
      simulation.ref.store %off to %x : i8, !ref
      %start = simulation.ref.load %s : !bit -> i1
      cf.cond_br %start, ^pulse, ^join
    ^pulse:
      simulation.ref.store %on to %x : i8, !ref
      cf.br ^join
    ^join:
      %feedback = simulation.ref.load %y : !ref -> i8
      %wide = arith.extui %early : i1 to i8
      %result = arith.xori %feedback, %wide : i8
      simulation.ref.store %result to %out : i8, !ref
      simulation.suspend.any %s, %g, %y, %base edges [0, 0, 0, 0] to ^body : !bit, !bit, !ref, !ref
    }
    simulation.func @b(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %x = simulation.context.storage %ctx[0] : !ref
      %y = simulation.context.storage %ctx[1] : !ref
      %base = simulation.context.storage %ctx[5] : !ref
      %on = arith.constant {test.guard} 5 : i8
      cf.br ^body
    ^body:
      %off = simulation.ref.load %base : !ref -> i8
      simulation.ref.store %off to %y : i8, !ref
      %w = simulation.ref.load %x : !ref -> i8
      %v = arith.cmpi eq, %w, %on : i8
      cf.cond_br %v, ^pulse, ^join
    ^pulse:
      simulation.ref.store %on to %y : i8, !ref
      cf.br ^join
    ^join:
      simulation.suspend.any %x, %base edges [0, 0] to ^body : !ref, !ref
    }
  }
}
