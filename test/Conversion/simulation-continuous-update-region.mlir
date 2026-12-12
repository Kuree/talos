// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @program {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 design
    simulation.code_unit.decl 1 in 0 continuous hierarchy "top.p.drive"
    simulation.func @drive(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %q: !simulation.ref<i8> {simulation.capture_kind = 3 : i32,
                                simulation.descriptor_id = 0 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 1 : i64,
          domain = 1 : i32, home_region = 10 : i32}> {
      %one = arith.constant 1 : i8
      %delay = simulation.time.constant 5
      simulation.continuous.update %one to %q after %delay site 1 : 0
          <{defer_resolution = false, raw_drivers = array<i1: false>}>
          : i8 to !simulation.ref<i8>
      simulation.return
    }
  }
}

// CHECK: %[[REGION:.*]] = llvm.mlir.constant(4 : i32)
// CHECK: llvm.call @talos_rt_v1_scheduler_continuous_update({{.*}}, %[[REGION]], %{{.*}}, %{{.*}}, %{{.*}}) :
