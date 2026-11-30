// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-fuse-compute-fragments{body-fusion=true},talos-sim-materialize-compute-fusion))' | FileCheck %s --check-prefix=GROUP
// RUN: talos-opt %s --pass-pipeline='builtin.module(test-talos-set-module-attributes{attrs="{schedule.native_scheduler = 0 : i32}"},simulation.design(talos-sim-build-compute-graph,talos-sim-fuse-compute-fragments{body-fusion=true},talos-sim-materialize-compute-fusion))' | FileCheck %s --check-prefix=GROUP
// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-fuse-compute-fragments{body-fusion=true},talos-sim-materialize-compute-fusion,simulation.func(talos-sim-thread-suspension),talos-sim-build-compute-graph,talos-sim-verify-compute-graph),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines)' | talos-translate --mlir-to-llvmir | FileCheck %s --check-prefix=NATIVE

// The common loop runs the task that drives the clock and owns both NBA
// barriers. The two compute actors share one compiled activation even though
// this design is not eligible for a closed generated evaluator. The bytecode
// oracle deliberately skips body fusion. Backedge variants are in
// simulation-local-group-task-backedge.mlir.
// GROUP: simulation.spawn @__talos_fused_
// GROUP-NOT: simulation.func private @a(
// GROUP-NOT: simulation.func private @b(
// GROUP: simulation.func private @driver(
// GROUP: simulation.task.call @tick
// GROUP: simulation.task.call @tick
// GROUP: simulation.func private @tick(
// GROUP: simulation.func private @consumer(
// GROUP: simulation.suspend.any
// GROUP: simulation.nba.enqueue
// GROUP: simulation.func private @__talos_fused_
// GROUP-SAME: schedule.native.region_body
// GROUP: simulation.suspend.edge posedge
// GROUP: simulation.nba.enqueue
// GROUP: simulation.nba.enqueue
// GROUP-NOT: simulation.suspend.edge
// NATIVE: @__talos_fused_{{[0-9_]+}}.__talos_process_descriptor = constant
// NATIVE-SAME: ptr @__talos_native_zero_requirements_v1
// NATIVE-SAME: ptr @talos_rt_v1_table_process_execute
// NATIVE-SAME: ptr @__talos_native_noop_destroy_v1
// NATIVE: define i32 @__talos_fused_{{[0-9_]+}}.__talos_table_body(
// NATIVE-NOT: llvm.coro
// NATIVE: ret i32

!ref = !simulation.ref<i32>
!clockref = !simulation.ref<i1>
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  schedule.native_scheduler = 1 : i32
} {
  simulation.design @local_group_task {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i32 design
    simulation.storage.decl 2 in 0 : i32 design
    simulation.storage.decl 3 in 0 : i32 design
    simulation.storage.decl 4 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "a"
    simulation.code_unit.decl 3 in 0 always hierarchy "b"
    simulation.code_unit.decl 4 in 0 initial hierarchy "driver"
    simulation.code_unit.decl 5 in 0 task hierarchy "tick"
    simulation.code_unit.decl 6 in 0 always hierarchy "consumer"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !clockref
      %a = simulation.context.storage %ctx[1] : !ref
      %b = simulation.context.storage %ctx[2] : !ref
      %published = simulation.context.storage %ctx[3] : !ref
      %seen = simulation.context.storage %ctx[4] : !ref
      %zero = arith.constant 0 : i32
      %low = arith.constant false
      simulation.ref.store %low to %clk : i1, !clockref
      simulation.ref.store %zero to %a : i32, !ref
      simulation.ref.store %zero to %b : i32, !ref
      simulation.ref.store %zero to %published : i32, !ref
      simulation.ref.store %zero to %seen : i32, !ref
      %pa = simulation.spawn @a(%ctx, %clk, %a, %published) : !simulation.context, !clockref, !ref, !ref -> !simulation.process
      %pc = simulation.spawn @consumer(%ctx, %published, %seen) : !simulation.context, !ref, !ref -> !simulation.process
      %pb = simulation.spawn @b(%ctx, %clk, %b) : !simulation.context, !clockref, !ref -> !simulation.process
      %driver = simulation.spawn @driver(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func private @a(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !clockref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %out: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %published: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      %condition = arith.constant true
      %one = arith.constant 1 : i32
      cf.br ^wait(%one : i32)
    ^wait(%state: i32):
      simulation.suspend.edge posedge %clk to ^body(%state : i32) : !clockref
    ^body(%carry: i32):
      %next = arith.addi %carry, %one : i32
      simulation.ref.store %carry to %published : i32, !ref
      simulation.nba.enqueue %carry to %out : (i32, !ref) -> ()
      cf.br ^wait(%carry : i32)
    }
    simulation.func private @b(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !clockref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %out: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      %condition = arith.constant true
      %two = arith.constant 2 : i32
      %one = arith.constant 1 : i32
      cf.br ^wait(%two : i32)
    ^wait(%state: i32):
      %waitvalue = arith.constant 2 : i32
      simulation.suspend.edge posedge %clk to ^body(%waitvalue : i32) : !clockref
    ^body(%carry: i32):
      %next = arith.addi %carry, %one : i32
      simulation.nba.enqueue %carry to %out : (i32, !ref) -> ()
      cf.br ^wait(%state : i32)
    }
    simulation.func private @driver(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 4 : i64}> {
      %delay = simulation.time.constant 1
      simulation.suspend.delay %delay to ^first
    ^first:
      simulation.task.call @tick(%ctx) arguments 1 to ^second : !simulation.context
    ^second:
      simulation.task.call @tick(%ctx) arguments 1 to ^done : !simulation.context
    ^done:
      %zero = arith.constant 0 : i32
      simulation.finish %ctx, %zero
      simulation.return
    }
    simulation.func private @tick(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 12 : i32, code_unit_id = 5 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !clockref
      %a = simulation.context.storage %ctx[1] : !ref
      %b = simulation.context.storage %ctx[2] : !ref
      %seen = simulation.context.storage %ctx[4] : !ref
      %high = arith.constant true
      simulation.ref.store %high to %clk : i1, !clockref
      %av = simulation.ref.load %a : !ref -> i32
      %bv = simulation.ref.load %b : !ref -> i32
      %sv = simulation.ref.load %seen : !ref -> i32
      %before = simulation.bytes.constant "before %0d %0d %0d"
      %channel = arith.constant 1 : i32
      simulation.display %ctx to %channel(%before, %av, %bv, %sv) newline = true radix = <decimal> flags = [0, 0, 0, 0] : !simulation.bytes, i32, i32, i32
      %delay = simulation.time.constant 1
      simulation.suspend.delay %delay to ^after
    ^after:
      %aa = simulation.ref.load %a : !ref -> i32
      %ba = simulation.ref.load %b : !ref -> i32
      %sa = simulation.ref.load %seen : !ref -> i32
      %after = simulation.bytes.constant "after %0d %0d %0d"
      simulation.display %ctx to %channel(%after, %aa, %ba, %sa) newline = true radix = <decimal> flags = [0, 0, 0, 0] : !simulation.bytes, i32, i32, i32
      %low = arith.constant false
      simulation.ref.store %low to %clk : i1, !clockref
      %again = simulation.time.constant 1
      simulation.suspend.delay %again to ^done
    ^done:
      simulation.return
    }
    // The first member wakes this outside actor. Its NBA in turn wakes it
    // again, requiring another Active/NBA iteration in the same time slot.
    simulation.func private @consumer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %published: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}, %seen: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64}) <{entry_kind = 3 : i32, code_unit_id = 6 : i64}> {
      %one = arith.constant 1 : i32
      %three = arith.constant 3 : i32
      cf.br ^wait
    ^wait:
      simulation.suspend.any %published, %seen edges [0, 0] to ^body : !ref, !ref
    ^body:
      %value = simulation.ref.load %seen : !ref -> i32
      %more = arith.cmpi ult, %value, %three : i32
      cf.cond_br %more, ^update, ^wait
    ^update:
      %next = arith.addi %value, %one : i32
      simulation.nba.enqueue %next to %seen : (i32, !ref) -> ()
      cf.br ^wait
    }
  }
}
