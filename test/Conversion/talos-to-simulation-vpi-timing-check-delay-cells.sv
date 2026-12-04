// RUN: talos -emit-slang %s | talos-opt --convert-slang-to-talos '--lower-talos-to-sim=vpi=full opt-level=0' | FileCheck %s
// RUN: talos -emit-slang %s | talos-opt --convert-slang-to-talos '--lower-talos-to-sim=vpi=read opt-level=0' | FileCheck %s --check-prefix=READ
// RUN: talos --top=top --vpi=full -O0 -emit-llvm %s -o - | FileCheck %s --check-prefix=LLVM
// RUN: talos --top=top --vpi=off -O0 -emit-llvm %s -o - | FileCheck %s --check-prefix=OFF
// RUN: talos -emit-slang %s | talos-opt --convert-slang-to-talos '--test-talos-set-module-attributes=attrs="{llvm.data_layout = \"e-m:e-p:64:64-i64:64-n8:16:32:64-S128\", llvm.target_triple = \"x86_64-unknown-linux-gnu\"}"' '--lower-talos-to-sim=vpi=full opt-level=0' '--encode-talos-sim-to-bytecode=vpi=full' --test-talos-print-bytecode -o /dev/null 2>&1 | FileCheck %s --check-prefix=BYTECODE

`timescale 1ns / 1ns

// IEEE 1800-2023 38.32: under --vpi=full, a timing check whose limits VPI may
// replace compares with the active limits in its delay cells, one per limit
// in argument order (31.2): 2-state i64 words of the design's state that
// start at its authored limits and that only vpi_put_delays writes.
module top(input clock, data, output reg setup_seen = 0, window_seen = 0);
  specify
    $setup(data, posedge clock, 4, setup_seen);
    $setuphold(posedge clock, data, 2, 3, window_seen);
  endspecify
endmodule

// CHECK: simulation.storage.decl [[SETUP:[0-9]+]] in 1 : i64 design hierarchy "{{[_a-z0-9]+}}.$vpi_delay_cell_0" {{.*}}{simulation.initial_value = 4 : i64}
// CHECK-NEXT: simulation.vpi_object.anchor @{{[_a-z0-9]+}} {{.*}}{simulation.vpi_delay_cells = array<i64: [[SETUP]]>, simulation.vpi_timing_check_has_notifier, simulation.vpi_timing_check_limit_corners = array<i64: 1, 4, 4, 4>, simulation.vpi_timing_check_limits = array<i64: 4>,
// CHECK: simulation.storage.decl [[FIRST:[0-9]+]] in 1 : i64 {{.*}}{simulation.initial_value = 2 : i64}
// CHECK-NEXT: simulation.storage.decl [[SECOND:[0-9]+]] in 1 : i64 {{.*}}{simulation.initial_value = 3 : i64}
// CHECK-NEXT: simulation.vpi_object.anchor @{{[_a-z0-9]+}} {{.*}}{simulation.vpi_delay_cells = array<i64: [[FIRST]], [[SECOND]]>, simulation.vpi_timing_check_has_notifier, simulation.vpi_timing_check_limit_corners = array<i64: 1, 2, 3, 2, 3, 2, 3>, simulation.vpi_timing_check_limits = array<i64: 2, 3>,

// The $setup coordinator loads its one limit, the $setuphold coordinator
// both of its limits, as ordinary captured state.
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK-SAME: %[[LIMIT_REF:[a-z0-9]+]]: !simulation.ref<i64> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = [[SETUP]] : i64}
// CHECK-SAME: simulation.vpi_delay_cells = array<i64: [[SETUP]]>
// CHECK: %[[LIMIT:.*]] = simulation.ref.load %[[LIMIT_REF]] : !simulation.ref<i64> -> i64
// CHECK: arith.cmpi ult, %{{.*}}, %[[LIMIT]] : i64
// CHECK-LABEL: simulation.func private @unit_3(
// CHECK-SAME: %[[FIRST_REF:[a-z0-9]+]]: !simulation.ref<i64> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = [[FIRST]] : i64}
// CHECK-SAME: %[[SECOND_REF:[a-z0-9]+]]: !simulation.ref<i64> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = [[SECOND]] : i64}
// CHECK-SAME: simulation.vpi_delay_cells = array<i64: [[FIRST]], [[SECOND]]>
// CHECK: simulation.ref.load %[[FIRST_REF]] : !simulation.ref<i64> -> i64
// CHECK-NEXT: simulation.ref.load %[[SECOND_REF]] : !simulation.ref<i64> -> i64

// READ-NOT: vpi_delay_cell
// READ-NOT: simulation.initial_value

// The state image starts the cells at 4, 2 and 3; the owner records are
// {kind 0 (timing check), object ID, first, count}.
// LLVM: @__talos_vpi_delay_cells = internal constant [3 x i64] [i64 [[B0:[0-9]+]], i64 [[B1:[0-9]+]], i64 [[B2:[0-9]+]]]
// LLVM: @__talos_vpi_delay_cell_owners = internal constant [8 x i64] [i64 0, i64 {{[0-9]+}}, i64 0, i64 1, i64 0, i64 {{[0-9]+}}, i64 1, i64 2]
// LLVM: @__talos_state_initializers_v1 = {{.*}}, i64 {{[0-9]+}}, i64 1, i64 1, i64 0, i64 {{[0-9]+}}, i64 1, i64 1, i64 0, i64 [[B2]], i64 2, i64 1, i64 0]
// LLVM-NOT: talos_rt_v1_vpi_timing_limits
// LLVM: call i32 @talos_rt_v1_vpi_bind_delay_cells(ptr %{{.*}}, ptr @__talos_vpi_delay_cells, i64 3, ptr @__talos_vpi_delay_cell_owners, i64 2)
// LLVM-NOT: talos_rt_v1_vpi_timing_limits
// LLVM-NOT: @__talos_vpi_delay_cells

// OFF-NOT: __talos_vpi_delay_cell
// OFF-NOT: talos_rt_v1_vpi_bind_delay_cells

// Bytecode loads each check's cells with ordinary state loads; no VPI
// intrinsic reads them.
// BYTECODE-NOT: id=0x0001048
