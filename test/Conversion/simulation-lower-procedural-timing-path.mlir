// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s
// RUN: talos-opt %s --encode-talos-sim-to-bytecode --test-talos-print-bytecode -o /dev/null 2>&1 | FileCheck %s --check-prefix=BYTECODE

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @procedural_timing_path_lowering {
    simulation.scope.decl 0
    simulation.net.decl 0 in 0 : !simulation.logic<1> design
    simulation.net.decl 1 in 0 : !simulation.logic<2> design
    simulation.driver.decl 0 in 0 drives 1 : !simulation.logic<2> design
    simulation.storage.decl 0 in 0 : !simulation.logic<2> design
    simulation.code_unit.decl 16 in 0 root_initializer hierarchy "__talos_root"
    simulation.code_unit.decl 17 in 0 function hierarchy "top.store"

    simulation.func @__talos_root(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 16 : i64}> {
      %dest = simulation.context.storage %ctx[0] :
          !simulation.ref<!simulation.logic<2>>
      %src = simulation.context.net %ctx[0] :
          !simulation.net<!simulation.logic<1>>
      simulation.timing_path.procedural.register %ctx, %dest inputs(%src)
          site 0 <{
        condition_group = 0 : i32,
        condition_kind = 0 : i32,
        delays = array<i64: 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6>,
        edge_identifier = 1 : i32,
        edge_sensitive = true,
        full = false,
        input_lows = array<i64: 0>,
        input_lsbs = array<i64: 0>,
        input_widths = array<i64: 1>,
        output_low = 0 : i64,
        output_root_width = 2 : i64,
        output_width = 2 : i64,
        pulse_error = array<i64: 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6>,
        pulse_reject = array<i64: 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6>
      }> : !simulation.ref<!simulation.logic<2>>, !simulation.net<!simulation.logic<1>>
      %driver = simulation.context.driver %ctx[0] :
          !simulation.driver<!simulation.logic<2>>
      // An output net that a switch with control number 3 drives from bit 1 of
      // its other net, and an interconnect delay, which has no input.
      %out = simulation.context.net %ctx[1] :
          !simulation.net<!simulation.logic<2>>
      simulation.timing_path.procedural.register %ctx, %out inputs(%src)
          sources(%out : !simulation.net<!simulation.logic<2>>) site 1 <{
        condition_group = 0 : i32, condition_kind = 0 : i32, delays = array<i64: 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6>,
        edge_identifier = 0 : i32, edge_sensitive = false, full = true,
        input_lows = array<i64: 0>, input_lsbs = array<i64: 0>,
        input_widths = array<i64: 1>, modules = array<i64: 5, 7>,
        output_low = 0 : i64, output_root_width = 2 : i64,
        output_width = 2 : i64, pulse_error = array<i64: 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6>, pulse_reject = array<i64: 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6>,
        source_runs = array<i64: 3, 1, 1, 1>
      }> : !simulation.net<!simulation.logic<2>>, !simulation.net<!simulation.logic<1>>
      simulation.timing_path.procedural.register %ctx, %out inputs()
          sources(%driver : !simulation.driver<!simulation.logic<2>>) site 2 <{
        condition_group = 0 : i32, condition_kind = 0 : i32, delays = array<i64: 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6>,
        edge_identifier = 0 : i32, edge_sensitive = false, full = false,
        input_lows = array<i64>, input_lsbs = array<i64>,
        input_widths = array<i64>, modules = array<i64: 5>,
        output_low = 0 : i64, output_root_width = 2 : i64,
        output_width = 2 : i64, pulse_error = array<i64: 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6>, pulse_reject = array<i64: 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6>,
        source_runs = array<i64: 0, 0, 0, 2>
      }> : !simulation.net<!simulation.logic<2>>
      simulation.return
    }

    simulation.func @store(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 17 : i64}> {
      %reference = simulation.context.storage %ctx[0] :
          !simulation.ref<!simulation.logic<2>>
      %value = simulation.logic.constant 1 : i2, 0 : i2 :
          !simulation.logic<2>
      simulation.ref.store_procedural_path %value to %reference site 0
          nonblocking = false : !simulation.ref<!simulation.logic<2>>,
          !simulation.logic<2>
      simulation.return
    }
  }
}

// CHECK-LABEL: llvm.func @__talos_root
// Default pulse limits share the table of transition delays.
// CHECK: %[[TABLE:.*]] = llvm.mlir.constant(dense<6> : vector<12xi64>)
// CHECK: llvm.store %[[TABLE]], %[[DELAYS:[a-zA-Z0-9_]+]]
// CHECK: llvm.call @talos_rt_v1_scheduler_procedural_path_register({{.*}}, %[[DELAYS]], %[[DELAYS]], %[[DELAYS]],
// CHECK: llvm.call @talos_rt_v1_scheduler_fail
// A source has its handle, the control number of its switch, the low bits in the
// source and in the output, and the width.
// CHECK: %[[CONTROL:.*]] = llvm.mlir.constant(3 : i64)
// CHECK: %[[AT:.*]] = llvm.getelementptr %[[SOURCES:.*]][8]
// CHECK: llvm.store %[[CONTROL]], %[[AT]]
// CHECK: %[[INNER:.*]] = llvm.mlir.constant(5 : i64)
// CHECK: %[[OUTER:.*]] = llvm.mlir.constant(7 : i64)
// CHECK: %[[INPUTS:.*]] = llvm.mlir.constant(1 : i32)
// CHECK-NEXT: llvm.mlir.constant(1 : i32)
// CHECK-NEXT: %[[SOURCE_COUNT:.*]] = llvm.mlir.constant(1 : i32)
// CHECK-NEXT: %[[MODULE_COUNT:.*]] = llvm.mlir.constant(2 : i32)
// CHECK-NEXT: llvm.call @talos_rt_v1_scheduler_procedural_path_register({{.*}}, %[[INPUTS]], {{.*}}, %[[SOURCE_COUNT]], %[[SOURCES]], %[[MODULE_COUNT]],
// CHECK: llvm.mlir.constant(1024 : i32)
// CHECK: llvm.mlir.constant(1 : i32)
// CHECK-NEXT: %[[NO_INPUTS:.*]] = llvm.mlir.constant(0 : i32)
// CHECK-NEXT: llvm.mlir.constant(1 : i32)
// CHECK-NEXT: llvm.mlir.constant(1 : i32)
// CHECK-NEXT: llvm.call @talos_rt_v1_scheduler_procedural_path_register({{.*}}, %[[NO_INPUTS]],
// CHECK-LABEL: llvm.func @store
// CHECK: llvm.call @talos_rt_v1_scheduler_procedural_path_store
// CHECK: llvm.call @talos_rt_v1_scheduler_fail
// CHECK-NOT: simulation.timing_path.procedural.register
// CHECK-NOT: simulation.ref.store_procedural_path

// BYTECODE-DAG: id=0x00010267
// BYTECODE-DAG: id=0x00010269
