// RUN: talos-opt %s \
// RUN:   --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph),encode-talos-sim-to-bytecode{vpi=off require-bytecode=true},convert-talos-sim-processes-to-llvm-coroutines)' \
// RUN:   | talos-translate --mlir-to-llvmir \
// RUN:   | %llc -filetype=obj -relocation-model=pic -o %t.o
// RUN: %target_cxx %t.o %runtime_link_flags -o %t.exe
// RUN: %t.exe --execution-tier=bytecode | FileCheck %s
// RUN: %t.exe | FileCheck %s

// $hypot, $asinh, $acosh and $atanh give the values of the C library functions
// also where sqrt(x*x+y*y) and the logarithm formulas overflow or cancel (IEEE
// 1800-2023 20.8.2, Table 20-4). The arguments come from simulation time, so
// nothing can be folded.
// CHECK: hypot 1.41421e+200 1.41421e-200
// CHECK: math -23.71900 461.21017 461.21017 1.0000000000e-10 1.0000000000e-10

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
      %delay = simulation.time.constant 10
      simulation.suspend.delay %delay to ^compute

    ^compute:
      %now = simulation.time.now %ctx
      %ten = simulation.time.to_real %now by 1
      %exponent = arith.constant 200.0 : f64
      %large = math.powf %ten, %exponent : f64
      %one = simulation.time.to_real %now by 10
      %small = arith.divf %one, %large : f64
      %digits = arith.constant 10.0 : f64
      %power = math.powf %ten, %digits : f64
      %negative = arith.negf %power : f64
      %tiny = arith.divf %one, %power : f64
      %hypot_large = simulation.real.hypot %large, %large
      %hypot_small = simulation.real.hypot %small, %small
      %asinh_negative = math.asinh %negative : f64
      %asinh_large = math.asinh %large : f64
      %acosh_large = math.acosh %large : f64
      %asinh_tiny = math.asinh %tiny : f64
      %atanh_tiny = math.atanh %tiny : f64
      %stdout = arith.constant 1 : i32
      %format0 = simulation.bytes.constant "hypot %g %g"
      simulation.display %ctx to %stdout(%format0, %hypot_large, %hypot_small)
          newline = true radix = <decimal> flags = [0, 4, 4]
          : !simulation.bytes, f64, f64
      %format1 = simulation.bytes.constant "math %.5f %.5f %.5f %.10e %.10e"
      simulation.display %ctx to %stdout(%format1, %asinh_negative,
          %asinh_large, %acosh_large, %asinh_tiny, %atanh_tiny)
          newline = true radix = <decimal> flags = [0, 4, 4, 4, 4, 4]
          : !simulation.bytes, f64, f64, f64, f64, f64
      simulation.finish %ctx, %stdout
      simulation.return
    }
  }
}
