// RUN: talos -emit-slang %s | talos-opt --convert-slang-to-talos '--lower-talos-to-sim=vpi=full opt-level=0' | FileCheck %s
// RUN: talos -emit-slang %s | talos-opt --convert-slang-to-talos '--lower-talos-to-sim=vpi=read opt-level=0' | FileCheck %s --check-prefix=READ
// RUN: talos --top=top --vpi=full -O0 -emit-llvm %s -o - | FileCheck %s --check-prefix=LLVM
// RUN: talos --top=top --vpi=full -O2 -emit-llvm %s -o - | FileCheck %s --check-prefix=GUARD
// RUN: talos --top=top --vpi=off -O0 -emit-llvm %s -o - | FileCheck %s --check-prefix=OFF
// RUN: talos -emit-slang %s | talos-opt --convert-slang-to-talos '--test-talos-set-module-attributes=attrs="{llvm.data_layout = \"e-m:e-p:64:64-i64:64-n8:16:32:64-S128\", llvm.target_triple = \"x86_64-unknown-linux-gnu\"}"' '--lower-talos-to-sim=vpi=full opt-level=0' '--encode-talos-sim-to-bytecode=vpi=full' --test-talos-print-bytecode -o /dev/null 2>&1 | FileCheck %s --check-prefix=BYTECODE

`timescale 1ns / 1ns

// IEEE 1800-2023 38.32: under --vpi=full, a gate whose delays VPI may replace
// loads its rise, fall and turn-off delays (28.16) from three delay cells:
// 2-state i64 words of the design's state that start at the gate's own
// delays and that only vpi_put_delays writes. A gate in a zero-delay module
// (E.7) cannot be written and keeps constant delays.
module top(input a, en, output y, z, u, v);
  buf #(2, 3) plain(y, a);
  bufif1 #(1, 2, 3) tri_gate(z, a, en);
  not undelayed(u, a);
  zeroed inner(a, v);
endmodule

`delay_mode_zero
module zeroed(input a, output v);
  buf #5 ignored(v, a);
endmodule

// CHECK: simulation.storage.decl [[RISE:[0-9]+]] in 1 : i64 design hierarchy "[[PLAIN_ANCHOR:[_a-z0-9]+]].$vpi_delay_cell_0" {{.*}}{simulation.initial_value = 2 : i64}
// CHECK-NEXT: simulation.storage.decl [[FALL:[0-9]+]] in 1 : i64 design hierarchy "[[PLAIN_ANCHOR]].$vpi_delay_cell_1" {{.*}}{simulation.initial_value = 3 : i64}
// CHECK-NEXT: simulation.storage.decl [[TURNOFF:[0-9]+]] in 1 : i64 design hierarchy "[[PLAIN_ANCHOR]].$vpi_delay_cell_2" {{.*}}{simulation.initial_value = 2 : i64}
// CHECK-NEXT: simulation.vpi_object.anchor @[[PLAIN_ANCHOR]] {{.*}}hierarchy "top.plain" {{.*}}{simulation.vpi_delay_cells = array<i64: [[RISE]], [[FALL]], [[TURNOFF]]>, simulation.vpi_primitive_delay_code_unit = [[PLAIN:[0-9]+]] : i64,{{.*}} simulation.vpi_primitive_delays = array<i64: 2, 3>,
// CHECK: {simulation.initial_value = 1 : i64}
// CHECK-NEXT: {simulation.initial_value = 2 : i64}
// CHECK-NEXT: {simulation.initial_value = 3 : i64}
// CHECK-NEXT: hierarchy "top.tri_gate" {{.*}}{simulation.vpi_delay_cells = array<i64: {{[0-9]+}}, {{[0-9]+}}, {{[0-9]+}}>,{{.*}} simulation.vpi_primitive_delays = array<i64: 1, 2, 3>,
// CHECK: {simulation.initial_value = 0 : i64}
// CHECK-NEXT: {simulation.initial_value = 0 : i64}
// CHECK-NEXT: {simulation.initial_value = 0 : i64}
// CHECK-NEXT: hierarchy "top.undelayed" {{.*}}{simulation.vpi_delay_cells = array<i64: {{[0-9]+}}, {{[0-9]+}}, {{[0-9]+}}>,{{.*}} simulation.vpi_primitive_delays = array<i64: 0>,
// CHECK: hierarchy "top.inner.ignored"
// CHECK-NOT: vpi_delay_cells
// CHECK-SAME: {simulation.vpi_primitive_delays = array<i64: 0>,

// The actor captures its cells as storage and loads them for each drive.
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: %[[RISE_REF:[a-z0-9]+]]: !simulation.ref<i64> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = [[RISE]] : i64}
// CHECK-SAME: %[[FALL_REF:[a-z0-9]+]]: !simulation.ref<i64> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = [[FALL]] : i64}
// CHECK-SAME: %[[TURNOFF_REF:[a-z0-9]+]]: !simulation.ref<i64> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = [[TURNOFF]] : i64}
// CHECK-SAME: code_unit_id = [[PLAIN]] : i64
// CHECK-SAME: simulation.vpi_delay_cells = array<i64: [[RISE]], [[FALL]], [[TURNOFF]]>
// CHECK: %[[R:.*]] = simulation.ref.load %[[RISE_REF]] : !simulation.ref<i64> -> i64
// CHECK-NEXT: %[[F:.*]] = simulation.ref.load %[[FALL_REF]] : !simulation.ref<i64> -> i64
// CHECK-NEXT: %[[O:.*]] = simulation.ref.load %[[TURNOFF_REF]] : !simulation.ref<i64> -> i64
// CHECK-NEXT: %[[RT:.*]] = simulation.time.scale %[[R]] by 1 signed = false : i64
// CHECK-NEXT: %[[FT:.*]] = simulation.time.scale %[[F]] by 1 signed = false : i64
// CHECK-NEXT: %[[OT:.*]] = simulation.time.scale %[[O]] by 1 signed = false : i64
// CHECK-NEXT: simulation.driver.drive_inertial {{.*}} after[%[[RT]], %[[FT]], %[[OT]]]
// The cells time the gate's output (28.16) but are no inputs: the gate waits
// on its input alone, and a delay write does not evaluate it.
// CHECK-NEXT: simulation.suspend.change %{{[a-z0-9]+}} to ^bb1 {{.*}} : !simulation.net<!simulation.logic<1>>{{$}}
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-COUNT-3: simulation.ref.load %{{.*}} : !simulation.ref<i64> -> i64
// CHECK: simulation.driver.drive_inertial_strength_pair
// CHECK-NEXT: simulation.suspend.any %{{[a-z0-9]+}}, %{{[a-z0-9]+}} edges [0, 0] to ^bb1 {{.*}} : !simulation.net<!simulation.logic<1>>, !simulation.net<!simulation.logic<1>>{{$}}
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK-COUNT-3: simulation.ref.load %{{.*}} : !simulation.ref<i64> -> i64
// CHECK: simulation.driver.drive_inertial
// CHECK-LABEL: simulation.func private @unit_3(
// CHECK-NOT: simulation.ref.load
// CHECK: simulation.driver.drive %
// CHECK-NOT: simulation.ref.load

// READ-NOT: vpi_delay_cell
// READ-NOT: simulation.initial_value

// The state image starts the nonzero cells at the 28.16 expansion of each
// gate's delays (2, 3, 2 / 1, 2, 3 as {bit offset, width, value, unknown}
// runs); the zero cells of `undelayed` need no run. The generated main binds
// the cells' bit offsets with owner records {kind 1 (primitive), actor code
// unit, first cell, count}, and the actors load the cells as state.
// LLVM: @__talos_vpi_delay_cells = internal constant [9 x i64] [i64 [[C0:[0-9]+]], i64 [[C1:[0-9]+]], i64 [[C2:[0-9]+]], i64 [[C3:[0-9]+]], i64 [[C4:[0-9]+]], i64 [[C5:[0-9]+]], i64 {{[0-9]+}}, i64 {{[0-9]+}}, i64 {{[0-9]+}}]
// LLVM: @__talos_vpi_delay_cell_owners = internal constant [12 x i64] [i64 1, i64 {{[0-9]+}}, i64 {{[036]}}, i64 3, i64 1, i64 {{[0-9]+}}, i64 {{[036]}}, i64 3, i64 1, i64 {{[0-9]+}}, i64 {{[036]}}, i64 3]
// LLVM: @__talos_state_initializers_v1 = {{.*}}[i64 {{[0-9]+}}, i64 1, i64 1, i64 0, i64 [[C1]], i64 2, i64 1, i64 0, i64 {{[0-9]+}}, i64 1, i64 1, i64 0, i64 [[C3]], i64 1, i64 1, i64 0, i64 {{[0-9]+}}, i64 1, i64 1, i64 0, i64 [[C5]], i64 2, i64 1, i64 0,
// LLVM: call i32 @talos_rt_v1_native_state_initialize(
// LLVM: call i32 @talos_rt_v1_vpi_bind_delay_cells(ptr %{{.*}}, ptr @__talos_vpi_delay_cells, i64 9, ptr @__talos_vpi_delay_cell_owners, i64 3)
// LLVM-NOT: @__talos_vpi_delay_cells

// Only vpi_put_delays writes a cell, storing both state planes, so the
// optimized actors load the cells (static handles 1 to 9) without the
// publication guard an input net keeps under --vpi=full.
// GUARD-NOT: @talos_rt_v1_static_specialization_guard(ptr %{{[0-9]+}}, i32 -1, i32 {{[1-9]}}, i32
// GUARD: @talos_rt_v1_static_specialization_guard(ptr %{{[0-9]+}}, i32 -1, i32 {{[1-9][0-9]+}}, i32
// GUARD-NOT: @talos_rt_v1_static_specialization_guard(ptr %{{[0-9]+}}, i32 -1, i32 {{[1-9]}}, i32

// OFF-NOT: __talos_vpi_delay_cell
// OFF-NOT: talos_rt_v1_vpi_bind_delay_cells

// Bytecode loads the cells with ordinary state loads (LOAD_STATE, opcode 27)
// into the delay registers of an unflagged inertial-driver intrinsic.
// BYTECODE: opcode=19
// BYTECODE-NEXT: opcode=27 flags=0 dst=[[R:[0-9]+]]
// BYTECODE-NEXT: opcode=27 flags=0 dst=[[F:[0-9]+]]
// BYTECODE-NEXT: opcode=27 flags=0 dst=[[O:[0-9]+]]
// BYTECODE: opcode=9 flags=0 dst=[[RT:[0-9]+]] src0=[[R]] 
// BYTECODE: opcode=9 flags=0 dst=[[FT:[0-9]+]] src0=[[F]] 
// BYTECODE: opcode=9 flags=0 dst=[[OT:[0-9]+]] src0=[[O]] 
// BYTECODE: intrinsic {{[0-9]+}}: id=0x00010236 inputs=8 outputs=0 flags=0
// BYTECODE: intrinsic {{[0-9]+}}: id=0x00010237 inputs=10 outputs=0 flags=0
// BYTECODE: site {{[0-9]+}}: signature={{[0-9]+}} id=0x00010236 inputs=[{{[0-9]+}}, {{[0-9]+}}, [[RT]], [[FT]], [[OT]], {{[0-9]+}}, {{[0-9]+}}, {{[0-9]+}}]
