// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s
// RUN: talos-opt %s --encode-talos-sim-to-bytecode='vpi=off' --test-talos-print-bytecode=state=true -o /dev/null 2>&1 | FileCheck %s --check-prefix=BC

// All planes of a resolved net subject to release retain the contribution
// even when the visible value is forced (6.6.7).
!s = !simulation.unpacked_struct<[
  #simulation.field<name = "r", type = f64, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "v", type = !simulation.logic<141>, ordinal = 1, packedOffset = 0>]>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
                   llvm.target_triple = "x86_64-unknown-linux-gnu"} {
  simulation.design @resolved {
    simulation.scope.decl 0
    simulation.net.decl 0 in 0 : f32 design {simulation.user_defined_net}
    simulation.net.decl 1 in 0 : f64 design {simulation.user_defined_net}
    simulation.net.decl 2 in 0 : !s design {simulation.user_defined_net}
    simulation.code_unit.decl 1 in 0 function hierarchy "resolve"
    simulation.func @resolve(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %f = simulation.context.net %ctx[0] : !simulation.net<f32>
      %r = simulation.context.net %ctx[1] : !simulation.net<f64>
      %s = simulation.context.net %ctx[2] : !simulation.net<!s>
      %a = arith.constant 1.0 : f32
      %b = arith.constant 2.0 : f64
      %c = simulation.aggregate.default : !s
      simulation.net.write %f = %a {simulation.continuous_store} : !simulation.net<f32>, f32
      simulation.net.write %r = %b {simulation.continuous_store} : !simulation.net<f64>, f64
      simulation.net.write %s = %c {simulation.continuous_store} : !simulation.net<!s>, !s
      simulation.return
    }
  }
}

// CHECK-COUNT-4: llvm.call @talos_rt_v1_native_state_store_continuous_plane
// BC-DAG: state 0: kind=net flags=512
// BC-DAG: state 1: kind=net flags=512
// BC-DAG: state 2: kind=net flags=513
// BC-DAG: opcode=28 flags=2 dst=0 src0=1
// BC-DAG: opcode=28 flags=2 dst=0 src0=2
// BC-DAG: opcode=28 flags=2 dst=0 src0=3
