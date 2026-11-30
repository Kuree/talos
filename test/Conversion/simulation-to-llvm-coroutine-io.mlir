// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s

module attributes {
  llvm.data_layout = "e-p:64:64-i64:64-i32:32-i16:16-i8:8",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @native_io {
    simulation.code_unit.decl 9000001 in 0 initial hierarchy "test.native_io.plain_io.9000001"
    simulation.code_unit.decl 9000002 in 0 initial hierarchy "test.native_io.suspend_io.9000002"
    simulation.code_unit.decl 9000003 in 0 function hierarchy "test.native_io.aggregate_display.9000003"
    simulation.scope.decl 0

    simulation.func @plain_io(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %fd: i32 {simulation.capture_kind = 2 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 9000001 : i64}> attributes {simulation.hierarchical_name = "top.plain"} {
      %format = simulation.bytes.constant "%m %l %0d"
      %path = simulation.bytes.constant "/dev/stdout"
      %mode = simulation.bytes.constant "w"
      %opened = simulation.file.open %ctx, %path, %mode :
          (!simulation.context, !simulation.bytes,
           !simulation.bytes) -> i32
      simulation.display %ctx to %fd(%format, %fd) newline = true radix = <decimal>
          flags = [0, 2, 0]
          <{library_cell = "work.plain", scope = "top.plain.named",
           time_multiplier = 1000 : i64}>
          : !simulation.bytes, i32
          loc("native_io.sv":7:9)
      simulation.file.close %ctx, %opened :
          (!simulation.context, i32) -> ()
      %line, %line_count = simulation.file.getline %ctx, %fd :
          (!simulation.context, i32) -> (i13, i32)
      %data, %read_count = simulation.file.read_packed %ctx, %fd :
          (!simulation.context, i32) -> (i13, i32)
      simulation.return
    }

    simulation.func @suspend_io(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %fd: i32 {simulation.capture_kind = 2 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 9000002 : i64}> attributes {simulation.hierarchical_name = "top.suspend"} {
      %format = simulation.bytes.constant "value=%0d"
      simulation.display %ctx to %fd(%format, %fd) newline = false radix = <decimal>
          flags = [0, 0] : !simulation.bytes, i32
      %delay = simulation.time.constant 1
      simulation.suspend.delay %delay to ^done
    ^done:
      simulation.return
    }

    simulation.func @aggregate_display(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %fd: i32 {simulation.capture_kind = 2 : i32},
        %value: !simulation.packed_array<79 : 0 x !simulation.logic<1>>
            {simulation.capture_kind = 2 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 9000003 : i64}> {
      %format = simulation.bytes.constant "%0h"
      %flat = simulation.packed.flatten %value :
          (!simulation.packed_array<79 : 0 x !simulation.logic<1>>) ->
          !simulation.logic<80>
      simulation.display %ctx to %fd(%format, %flat) newline = false radix = <hex>
          flags = [0, 0] : !simulation.bytes, !simulation.logic<80>
      simulation.return
    }
  }
}

// CHECK-DAG: llvm.mlir.global internal constant @{{.*}}("top.plain.named")
// CHECK-DAG: llvm.mlir.global internal constant @{{.*}}("work.plain")
// CHECK-DAG: llvm.mlir.global internal constant @{{.*}}("/dev/stdout")
// CHECK-DAG: llvm.mlir.global internal constant @{{.*}}("w")
// CHECK-DAG: llvm.func @talos_rt_v1_display
// CHECK-DAG: llvm.func @talos_rt_v1_file_open
// CHECK-DAG: llvm.func @talos_rt_v1_file_close
// CHECK-DAG: llvm.func @talos_rt_v1_file_getline
// CHECK-DAG: llvm.func @talos_rt_v1_file_read
// CHECK-DAG: llvm.func @talos_rt_v1_buffer_release
// CHECK-LABEL: llvm.func @plain_io(
// CHECK: llvm.call @talos_rt_v1_file_open
// CHECK: llvm.call @talos_rt_v1_display
// CHECK: llvm.icmp "eq"
// CHECK: llvm.cond_br
// CHECK: llvm.call @talos_rt_v1_file_close
// CHECK: llvm.call @talos_rt_v1_file_getline
// CHECK: "llvm.intr.memcpy"
// CHECK: llvm.call @talos_rt_v1_buffer_release
// CHECK: llvm.call @talos_rt_v1_file_read
// CHECK: "llvm.intr.memcpy"
// CHECK: llvm.return {{.*}} : i32
// CHECK-LABEL: llvm.func @plain_io.__talos_native_execute
// CHECK: llvm.call @plain_io
// CHECK: llvm.return {{.*}} : i32
// CHECK-LABEL: llvm.func @suspend_io.__talos_coro_ramp
// CHECK: llvm.call @talos_rt_v1_display
// CHECK: llvm.icmp "eq"
// CHECK: llvm.cond_br
// CHECK: llvm.getelementptr {{.*}}[0, 10]
// CHECK: llvm.store {{.*}} {alignment = 4 : i64} : i32, !llvm.ptr
// CHECK-LABEL: llvm.func @aggregate_display(
// CHECK-SAME: %{{.*}}: !llvm.ptr, %{{.*}}: i32, %{{.*}}: i80, %{{.*}}: i80) -> i32
// CHECK: llvm.call @talos_rt_v1_display
// CHECK: llvm.cond_br
// CHECK-NOT: simulation.packed.
// CHECK-NOT: simulation.
// CHECK-NOT: runtime.
// CHECK-NOT: unrealized_conversion_cast
