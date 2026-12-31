// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep))' -o %t.planned.mlir
// RUN: talos-opt %t.planned.mlir --convert-talos-sim-processes-to-llvm-coroutines -o %t.llvm.mlir
// RUN: FileCheck %s < %t.llvm.mlir
// RUN: talos-opt %t.planned.mlir '--test-talos-set-module-attributes=attrs="{llvm.target_triple = \"wasm32-unknown-emscripten\", llvm.data_layout = \"e-m:e-p:32:32-i64:64-n32:64-S128\"}"' > %t.wasm.mlir
// RUN: talos-opt %t.wasm.mlir --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s --check-prefix=CHECK --check-prefix=WASM

// WASM: module attributes {{.*}}llvm.data_layout = "e-m:e-p:32:32-i64:64-n32:64-S128"
// WASM-SAME: llvm.target_triple = "wasm32-unknown-emscripten"

// Optional dump operations remain cold checkpoints. Their mere presence must
// not remove the periodic Tier-1 plan. The loop reads the runtime's postponed
// byte through its control and, while a dump is open, ends each slot in the
// runtime's hook (IEEE 1800-2023 21.7), so dumping keeps the loop.
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  schedule.native_scheduler = 3 : i32
} {
  simulation.design @optional_dump {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer
        hierarchy "optional_dump.root"
    simulation.code_unit.decl 2 in 0 always
        hierarchy "optional_dump.clock"
    simulation.code_unit.decl 3 in 0 always
        hierarchy "optional_dump.consume"
    simulation.storage.decl 0 in 0 : !simulation.logic<1> design
    simulation.storage.decl 1 in 0 : !simulation.logic<32> design
    simulation.storage.decl 2 in 0 : !simulation.logic<64> design
    simulation.storage.decl 3 in 0 : !simulation.logic<8> design

    simulation.func @root(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clock = simulation.context.storage %ctx[0] :
          !simulation.ref<!simulation.logic<1>>
      %data = simulation.context.storage %ctx[1] :
          !simulation.ref<!simulation.logic<32>>
      %index = simulation.context.storage %ctx[2] :
          !simulation.ref<!simulation.logic<64>>
      %sink = simulation.context.storage %ctx[3] :
          !simulation.ref<!simulation.logic<8>>
      %flag = simulation.ref.load %index :
          !simulation.ref<!simulation.logic<64>> -> !simulation.logic<64>
      %bits = simulation.logic.to_bits %flag : !simulation.logic<64> -> i64
      %zero = arith.constant 0 : i64
      %enabled = arith.cmpi ne, %bits, %zero : i64
      cf.cond_br %enabled, ^dump, ^start
    ^dump:
      %levels = arith.constant 0 : i64
      %scope = simulation.bytes.constant ""
      simulation.dump.vars %ctx, %levels, %scope :
          (!simulation.context, i64, !simulation.bytes) -> ()
      cf.br ^start
    ^start:
      %c = simulation.spawn @clock(%ctx, %clock) :
          !simulation.context, !simulation.ref<!simulation.logic<1>>
          -> !simulation.process
      %p = simulation.spawn @consume(%ctx, %clock, %data, %index, %sink) :
          !simulation.context, !simulation.ref<!simulation.logic<1>>,
          !simulation.ref<!simulation.logic<32>>,
          !simulation.ref<!simulation.logic<64>>,
          !simulation.ref<!simulation.logic<8>> -> !simulation.process
      simulation.return
    }

    simulation.func @clock(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<!simulation.logic<1>>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 1
      simulation.suspend.delay %delay to ^toggle
          <{site = #schedule.continuation<id = 1>,
           timing = #schedule.timing_site<id = 0, kind = calendar>}>
    ^toggle:
      %old = simulation.ref.load %clock :
          !simulation.ref<!simulation.logic<1>> -> !simulation.logic<1>
      %new = simulation.logic.unary bit_not %old :
          (!simulation.logic<1>) -> !simulation.logic<1>
      simulation.ref.store %new to %clock : !simulation.logic<1>,
          !simulation.ref<!simulation.logic<1>>
      cf.br ^wait
    }

    simulation.func @consume(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<!simulation.logic<1>>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 0 : i64},
        %data: !simulation.ref<!simulation.logic<32>>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 1 : i64},
        %index: !simulation.ref<!simulation.logic<64>>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 2 : i64},
        %sink: !simulation.ref<!simulation.logic<8>>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 3 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.change %clock to ^resume
          <{site = #schedule.continuation<id = 2>}> :
          !simulation.ref<!simulation.logic<1>>
    ^resume:
      %low = simulation.ref.load %index :
          !simulation.ref<!simulation.logic<64>> -> !simulation.logic<64>
      %slice = simulation.ref.dyn_extract %data from %low :
          (!simulation.ref<!simulation.logic<32>>,
           !simulation.logic<64>) -> !simulation.ref<!simulation.logic<8>>
      %value = simulation.ref.load %slice :
          !simulation.ref<!simulation.logic<8>> -> !simulation.logic<8>
      simulation.nba.enqueue %value to %sink :
          (!simulation.logic<8>, !simulation.ref<!simulation.logic<8>>) -> ()
      %bits = simulation.logic.to_bits %low : !simulation.logic<64> -> i64
      %zero = arith.constant 0 : i64
      %show = arith.cmpi ne, %bits, %zero : i64
      cf.cond_br %show, ^display, ^wait
    ^display:
      %format = simulation.bytes.constant "value=%h"
      %stdout = arith.constant 1 : i32
      %previous = simulation.ref.load %sink :
          !simulation.ref<!simulation.logic<8>> -> !simulation.logic<8>
      simulation.display %ctx to %stdout(%format, %previous)
          newline = true radix = <decimal> flags = [0, 0] :
          !simulation.bytes, !simulation.logic<8>
      cf.br ^wait
    }
  }
}

// CHECK-LABEL: llvm.func @__talos_aot_schedule_run_v1(
// CHECK: %[[CONTROL:.*]] = llvm.alloca {{.*}} x !llvm.struct<(ptr, ptr, i64, ptr, ptr, ptr)>
// CHECK: llvm.call @talos_rt_v2_scheduler_prepare_periodic_aot({{.*}}, %[[CONTROL]])
// Pointer-sized control fields must use typed struct indices, not the host's
// byte offsets. The extra RUN exercises this exact path with wasm32 layout.
// CHECK: %[[TERMINATION:.*]] = llvm.getelementptr %[[CONTROL]][0, 1] : (!llvm.ptr) -> !llvm.ptr, !llvm.struct<(ptr, ptr, i64, ptr, ptr, ptr)>
// CHECK-NEXT: %[[TERMINATION_PTR:.*]] = llvm.load %[[TERMINATION]] : !llvm.ptr -> !llvm.ptr
// CHECK: %[[TIME:.*]] = llvm.getelementptr %[[CONTROL]][0, 0] : (!llvm.ptr) -> !llvm.ptr, !llvm.struct<(ptr, ptr, i64, ptr, ptr, ptr)>
// CHECK-NEXT: llvm.load %[[TIME]] : !llvm.ptr -> !llvm.ptr
// CHECK: %[[DEADLINE:.*]] = llvm.getelementptr %[[CONTROL]][0, 2] : (!llvm.ptr) -> !llvm.ptr, !llvm.struct<(ptr, ptr, i64, ptr, ptr, ptr)>
// CHECK-NEXT: llvm.load %[[DEADLINE]] {{.*}} : !llvm.ptr -> i64
// CHECK: %[[HOOKS:.*]] = llvm.getelementptr %[[CONTROL]][0, 3] : (!llvm.ptr) -> !llvm.ptr, !llvm.struct<(ptr, ptr, i64, ptr, ptr, ptr)>
// CHECK-NEXT: %[[HOOKS_PTR:.*]] = llvm.load %[[HOOKS]] : !llvm.ptr -> !llvm.ptr
// The design contains only dump tasks. Leave the monitor table untouched.
// CHECK-NOT: llvm.getelementptr %[[CONTROL]][0, {{[45]}}]
// No runtime work runs inside the exclusive loop without leaving it, so it
// reads the postponed byte once per entry and tests that value at slot ends.
// CHECK-NEXT: %[[HOOK_BYTE:.*]] = llvm.load %[[HOOKS_PTR]] {{.*}}: !llvm.ptr -> i8
// CHECK-NEXT: %[[ZERO:.*]] = llvm.mlir.constant(0 : i8) : i8
// CHECK-NEXT: %[[ACTIVE:.*]] = llvm.icmp "ne" %[[HOOK_BYTE]], %[[ZERO]] : i8
// CHECK: llvm.load %[[TERMINATION_PTR]] {{.*}} : !llvm.ptr -> i32
// CHECK: llvm.call @talos_rt_v2_scheduler_handoff_periodic_aot
// CHECK: llvm.cond_br %[[ACTIVE]], ^[[HOOKED:bb[0-9]+]], ^bb{{[0-9]+}}
// CHECK-NEXT: ^[[HOOKED]]:
// CHECK-NEXT: llvm.call @talos_rt_v1_scheduler_postponed_slot_aot(
