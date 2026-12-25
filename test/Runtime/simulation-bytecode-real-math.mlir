// RUN: talos-opt %s \
// RUN:   --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph),encode-talos-sim-to-bytecode{vpi=off require-bytecode=true},convert-talos-sim-processes-to-llvm-coroutines)' \
// RUN:   | talos-translate --mlir-to-llvmir \
// RUN:   | %llc -filetype=obj -relocation-model=pic -o %t.o
// RUN: %target_cxx %t.o %runtime_link_flags -o %t.exe
// RUN: %t.exe --execution-tier=bytecode | FileCheck %s
// RUN: %t.exe | FileCheck %s

// Each real math function gives the value of the C library function that Table
// 20-4 names (IEEE 1800-2023 20.8.2) in the bytecode tier too. The arguments
// come from simulation time, so nothing can be folded.
// CHECK: math 0.91629 0.39794 12.18249 1.58114 2.00000 3.00000
// CHECK: math 0.59847 -0.80114 -0.74702 0.52360 1.04720 1.19029
// CHECK: math 6.05020 6.13229 0.98661 1.64723 1.56680 0.54931 0.19740

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @real_math {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 9920000 in 0 root_initializer hierarchy "top.root"
    simulation.code_unit.decl 9920001 in 0 initial hierarchy "top.math"

    simulation.func @__talos_root(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 9920000 : i64}> {
      %math = simulation.spawn @math(%ctx) :
          !simulation.context -> !simulation.process
      simulation.return
    }

    simulation.func private @math(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 9920001 : i64}> {
      %delay = simulation.time.constant 5
      simulation.suspend.delay %delay to ^compute

    ^compute:
      %now = simulation.time.now %ctx
      %half = simulation.time.to_real %now by 10
      %value = simulation.time.to_real %now by 2
      %log = math.log %value : f64
      %log10 = math.log10 %value : f64
      %exp = math.exp %value : f64
      %sqrt = math.sqrt %value : f64
      %floor = math.floor %value : f64
      %ceil = math.ceil %value : f64
      %sin = math.sin %value : f64
      %cos = math.cos %value : f64
      %tan = math.tan %value : f64
      %asin = math.asin %half : f64
      %acos = math.acos %half : f64
      %atan = math.atan %value : f64
      %sinh = math.sinh %value : f64
      %cosh = math.cosh %value : f64
      %tanh = math.tanh %value : f64
      %asinh = math.asinh %value : f64
      %acosh = math.acosh %value : f64
      %atanh = math.atanh %half : f64
      %atan2 = math.atan2 %half, %value : f64
      %stdout = arith.constant 1 : i32
      %format0 = simulation.bytes.constant "math %.5f %.5f %.5f %.5f %.5f %.5f"
      simulation.display %ctx to %stdout(%format0, %log, %log10, %exp,
          %sqrt, %floor, %ceil)
          newline = true radix = <decimal> flags = [0, 4, 4, 4, 4, 4, 4]
          : !simulation.bytes, f64, f64, f64, f64, f64, f64
      %format1 = simulation.bytes.constant "math %.5f %.5f %.5f %.5f %.5f %.5f"
      simulation.display %ctx to %stdout(%format1, %sin, %cos, %tan, %asin,
          %acos, %atan)
          newline = true radix = <decimal> flags = [0, 4, 4, 4, 4, 4, 4]
          : !simulation.bytes, f64, f64, f64, f64, f64, f64
      %format2 = simulation.bytes.constant "math %.5f %.5f %.5f %.5f %.5f %.5f %.5f"
      simulation.display %ctx to %stdout(%format2, %sinh, %cosh, %tanh,
          %asinh, %acosh, %atanh, %atan2)
          newline = true radix = <decimal> flags = [0, 4, 4, 4, 4, 4, 4, 4]
          : !simulation.bytes, f64, f64, f64, f64, f64, f64, f64
      simulation.finish %ctx, %stdout
      simulation.return
    }
  }
}
