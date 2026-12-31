// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s

// A process keeps values of both real types across a delay
// (IEEE 1800-2023 6.12, 9.4.1).

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "aarch64-unknown-linux-gnu"
} {
  simulation.design @real_continuation {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 initial hierarchy "real_continuation.keep"

    simulation.func @keep(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 1 : i64}> {
      %delay = simulation.time.constant 5
      %short = arith.constant 5.0e-01 : f32
      %long = arith.constant 2.5e-01 : f64
      cf.br ^loop(%short, %long : f32, f64)
    ^loop(%a: f32, %b: f64):
      %next_a = arith.addf %a, %short : f32
      %next_b = arith.addf %b, %long : f64
      simulation.suspend.delay %delay to ^loop(%next_a, %next_b : f32, f64)
    }
  }
}

// CHECK-DAG: %[[A:.*]] = llvm.fadd %{{.*}}, %{{.*}} : f32
// CHECK-DAG: %[[B:.*]] = llvm.fadd %{{.*}}, %{{.*}} : f64
// CHECK-DAG: llvm.store %[[A]], %{{.*}} : f32, !llvm.ptr
// CHECK-DAG: llvm.store %[[B]], %{{.*}} : f64, !llvm.ptr
