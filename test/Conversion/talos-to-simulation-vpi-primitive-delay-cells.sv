// RUN: talos -emit-slang %s | talos-opt --convert-slang-to-talos '--lower-talos-to-sim=vpi=full opt-level=0' | FileCheck %s
// RUN: talos -emit-slang %s | talos-opt --convert-slang-to-talos '--lower-talos-to-sim=vpi=read opt-level=0' | FileCheck %s --check-prefix=READ
// RUN: talos --top=top --vpi=full -O0 -emit-llvm %s -o - | FileCheck %s --check-prefix=LLVM
// RUN: talos --top=top --vpi=full -O2 -emit-llvm %s -o - | FileCheck %s --check-prefix=GUARD
// RUN: talos --top=top --vpi=off -O0 -emit-llvm %s -o - | FileCheck %s --check-prefix=OFF
// RUN: talos --top=top --vpi=full -O3 --native-scheduler=auto --mlir-timing -emit-llvm %s -o /dev/null 2>&1 | FileCheck %s --check-prefix=PLAN
// RUN: talos -emit-slang %s | talos-opt --convert-slang-to-talos '--test-talos-set-module-attributes=attrs="{llvm.data_layout = \"e-m:e-p:64:64-i64:64-n8:16:32:64-S128\", llvm.target_triple = \"x86_64-unknown-linux-gnu\"}"' '--lower-talos-to-sim=vpi=full opt-level=0' '--encode-talos-sim-to-bytecode=vpi=full' --test-talos-print-bytecode -o /dev/null 2>&1 | FileCheck %s --check-prefix=BYTECODE

`timescale 1ns / 1ns

// IEEE 1800-2023 38.32: under --vpi=full, a gate whose delays VPI may replace
// loads its rise, fall and turn-off delays (28.16) from three delay cells:
// 2-state i64 words of the design's state that start at the gate's own
// delays and that only vpi_put_delays writes. A gate without a delay
// specification has zero delays (28.16): it drives plainly and has no cells,
// and only its bytecode reads the delays VPI may give it, through the marked
// drives. A gate in a zero-delay module (E.7) cannot be written and keeps
// constant delays.
module top(input a, en, output y, z, u, v, w);
  buf #(2, 3) plain(y, a);
  bufif1 #(1, 2, 3) tri_gate(z, a, en);
  not undelayed(u, a);
  zeroed inner(a, v);
  bufif1 open_tri(w, a, en);
endmodule

// The delayed gates keep their own processes runtime-owned. The undelayed
// gates stay in the generated plan: each drives plainly, as it would were VPI
// unable to give it delays.
// PLAN-NOT: withheld actor: {{.*}}delay-cells.sv":[[# @LINE - 8]]:
// PLAN-NOT: withheld actor: {{.*}}delay-cells.sv":[[# @LINE - 7]]:
// PLAN: withheld actor: {{.*}}delay-cells.sv":[[# @LINE - 12]]:{{.*}} reason=delayed continuous assignment is runtime-owned
// PLAN-NOT: withheld actor: {{.*}}delay-cells.sv":[[# @LINE - 11]]:
// PLAN-NOT: withheld actor: {{.*}}delay-cells.sv":[[# @LINE - 10]]:

`delay_mode_zero
module zeroed(input a, output v);
  buf #5 ignored(v, a);
endmodule

// CHECK: simulation.storage.decl [[RISE:[0-9]+]] in 1 : i64 design hierarchy "[[PLAIN_ANCHOR:[_a-z0-9]+]].$vpi_delay_cell_0" {{.*}}{simulation.initial_value = 2 : i64}
// CHECK-NEXT: simulation.storage.decl [[FALL:[0-9]+]] in 1 : i64 design hierarchy "[[PLAIN_ANCHOR]].$vpi_delay_cell_1" {{.*}}{simulation.initial_value = 3 : i64}
// CHECK-NEXT: simulation.storage.decl [[TURNOFF:[0-9]+]] in 1 : i64 design hierarchy "[[PLAIN_ANCHOR]].$vpi_delay_cell_2" {{.*}}{simulation.initial_value = 2 : i64}
// CHECK-NEXT: simulation.vpi_object.anchor @[[PLAIN_ANCHOR]] {{.*}}hierarchy "top.plain" {{.*}}{simulation.vpi_delay_cells = array<i64: [[RISE]], [[FALL]], [[TURNOFF]]>, simulation.vpi_primitive_delay_code_unit = [[PLAIN:[0-9]+]] : i64,{{.*}} simulation.vpi_primitive_delays = array<i64: 2, 3>}
// CHECK: {simulation.initial_value = 1 : i64}
// CHECK-NEXT: {simulation.initial_value = 2 : i64}
// CHECK-NEXT: {simulation.initial_value = 3 : i64}
// CHECK-NEXT: hierarchy "top.tri_gate" {{.*}}{simulation.vpi_delay_cells = array<i64: {{[0-9]+}}, {{[0-9]+}}, {{[0-9]+}}>,{{.*}} simulation.vpi_primitive_delays = array<i64: 1, 2, 3>}
// CHECK-NOT: simulation.storage.decl
// CHECK: hierarchy "top.undelayed"
// CHECK-NOT: vpi_delay_cells
// CHECK-SAME: {simulation.vpi_delay_site_drivers = array<i64: [[U_DRIVER:[0-9]+]], 0>, simulation.vpi_primitive_delay_code_unit = [[UNDELAYED:[0-9]+]] : i64,{{.*}} simulation.vpi_primitive_delays = array<i64: 0>}
// CHECK: hierarchy "top.inner.ignored"
// CHECK-NOT: vpi_delay_cells
// CHECK-SAME: {simulation.vpi_primitive_delay_corners = array<i64: 1, 0, 0, 0>, simulation.vpi_primitive_delays = array<i64: 0>}
// The polarity banks of a conditional gate's output (28.6) are one site.
// CHECK-NOT: simulation.storage.decl
// CHECK: hierarchy "top.open_tri"
// CHECK-NOT: vpi_delay_cells
// CHECK-SAME: {simulation.vpi_delay_site_drivers = array<i64: [[LOW:[0-9]+]], 0, [[HIGH:[0-9]+]], 0>,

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
// The undelayed gate drives its own driver plainly, marked as its site.
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK-SAME: %[[U:[a-z0-9]+]]: !simulation.driver<!simulation.logic<1>> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = [[U_DRIVER]] : i64}
// CHECK-SAME: code_unit_id = [[UNDELAYED]] : i64
// CHECK-NOT: simulation.ref.load
// CHECK-NOT: drive_inertial
// CHECK: simulation.driver.drive %[[U]] = %{{[0-9]+}}  {simulation.vpi_delay_site = #simulation.vpi_delay_site<>}
// CHECK-NOT: drive_inertial
// CHECK-LABEL: simulation.func private @unit_3(
// CHECK-NOT: simulation.ref.load
// CHECK: simulation.driver.drive %
// CHECK-NOT: simulation.ref.load
// CHECK-LABEL: simulation.func private @unit_4(
// CHECK-SAME: %[[L:[a-z0-9]+]]: !simulation.driver<!simulation.logic<1>> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = [[LOW]] : i64, simulation.strength_driver_bank = 0 : i32}
// CHECK-SAME: %[[H:[a-z0-9]+]]: !simulation.driver<!simulation.logic<1>> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = [[HIGH]] : i64, simulation.strength_driver_bank = 1 : i32}
// CHECK-NOT: drive_inertial
// CHECK: simulation.driver.drive %[[L]] = %{{[0-9]+}}  {schedule.defer_net_resolution, simulation.vpi_delay_site = #simulation.vpi_delay_site<bank = 0>}
// CHECK-NEXT: simulation.driver.drive %[[H]] = %{{[0-9]+}}  {simulation.vpi_delay_site = #simulation.vpi_delay_site<bank = 1>}
// CHECK-NOT: drive_inertial

// READ-NOT: vpi_delay_cell
// READ-NOT: simulation.initial_value

// The state image starts the cells at the 28.16 expansion of each delayed
// gate's delays (2, 3, 2 / 1, 2, 3 as {bit offset, width, value, unknown}
// runs). The generated main binds the cells' bit offsets with owner records
// {kind 1 (primitive), actor code unit, first cell, count}, and the actors
// load the cells as state. Before them it binds the undelayed gates' sites
// {driver bit offset, width, gate code unit, component, flags} in the order
// the bytecode stores name them (undelayed, then open_tri's two banks), and
// the bytecode function of each gate, by code unit. No gate publishes state
// before a site drive in one activation: open_tri's low bank leaves the net
// unresolved, so the exposure table is empty.
// LLVM: @__talos_vpi_delay_cells = internal constant [6 x i64] [i64 [[C0:[0-9]+]], i64 [[C1:[0-9]+]], i64 [[C2:[0-9]+]], i64 [[C3:[0-9]+]], i64 [[C4:[0-9]+]], i64 [[C5:[0-9]+]]]
// LLVM: @__talos_vpi_delay_cell_owners = internal constant [8 x i64] [i64 1, i64 {{[0-9]+}}, i64 {{[03]}}, i64 3, i64 1, i64 {{[0-9]+}}, i64 {{[03]}}, i64 3]
// LLVM-NEXT: @__talos_vpi_gate_sites = internal constant [15 x i64] [i64 {{[0-9]+}}, i64 1, i64 [[U_UNIT:[0-9]+]], i64 0, i64 0, i64 {{[0-9]+}}, i64 1, i64 [[T_UNIT:[0-9]+]], i64 0, i64 0, i64 {{[0-9]+}}, i64 1, i64 [[T_UNIT]], i64 0, i64 0]
// LLVM-NEXT: @__talos_vpi_gate_functions = internal constant [4 x i64] [i64 [[T_UNIT]], i64 {{[0-9]+}}, i64 [[U_UNIT]], i64 {{[0-9]+}}]
// LLVM: @__talos_state_initializers_v1 = {{.*}}[i64 {{[0-9]+}}, i64 1, i64 1, i64 0, i64 [[C1]], i64 2, i64 1, i64 0, i64 {{[0-9]+}}, i64 1, i64 1, i64 0, i64 [[C3]], i64 1, i64 1, i64 0, i64 {{[0-9]+}}, i64 1, i64 1, i64 0, i64 [[C5]], i64 2, i64 1, i64 0,
// LLVM: call i32 @talos_rt_v1_native_state_initialize(
// LLVM: call i32 @talos_rt_v1_vpi_bind_gate_sites(ptr %{{.*}}, ptr @__talos_vpi_gate_sites, i64 3, ptr @__talos_vpi_gate_functions, i64 2, ptr null, i64 0)
// LLVM: call i32 @talos_rt_v1_vpi_bind_delay_cells(ptr %{{.*}}, ptr @__talos_vpi_delay_cells, i64 6, ptr @__talos_vpi_delay_cell_owners, i64 2)
// LLVM-NOT: @__talos_vpi_delay_cells

// Only vpi_put_delays writes a cell, storing both state planes, so the
// optimized actors load the cells (static handles 1 to 6) without the
// publication guard an input net keeps under --vpi=full.
// GUARD-NOT: @talos_rt_v1_static_specialization_guard(ptr %{{[0-9]+}}, i32 -1, i32 {{[1-6]}}, i32
// GUARD: @talos_rt_v1_static_specialization_guard(ptr %{{[0-9]+}}, i32 -1, i32 {{[7-9]|[1-9][0-9]+}}, i32
// GUARD-NOT: @talos_rt_v1_static_specialization_guard(ptr %{{[0-9]+}}, i32 -1, i32 {{[1-6]}}, i32

// OFF-NOT: __talos_vpi_delay_cell
// OFF-NOT: __talos_vpi_gate
// OFF-NOT: talos_rt_v1_vpi_bind_delay_cells
// OFF-NOT: talos_rt_v1_vpi_bind_gate_sites

// Bytecode loads the cells with ordinary state loads (LOAD_STATE, opcode 27)
// into the delay registers of an unflagged inertial-driver intrinsic.
// BYTECODE: opcode=19
// BYTECODE-NEXT: opcode=27 flags=0 dst=[[R:[0-9]+]]
// BYTECODE-NEXT: opcode=27 flags=0 dst=[[F:[0-9]+]]
// BYTECODE-NEXT: opcode=27 flags=0 dst=[[O:[0-9]+]]
// The undelayed gates' output stores (STORE_STATE, opcode 28) carry the gate
// site flag (8) and their site in the immediate. open_tri's banks add
// LOW_BANK (16, after DEFER_NET_RESOLUTION 4) and HIGH_BANK (32).
// BYTECODE: opcode=28 flags=28 dst=0 src0={{[0-9]+}} src1={{[0-9]+}} src2=0 aux=0 imm=1
// BYTECODE-NEXT: opcode=28 flags=40 dst=0 src0={{[0-9]+}} src1={{[0-9]+}} src2=0 aux=0 imm=2
// BYTECODE: opcode=28 flags=8 dst=0 src0={{[0-9]+}} src1={{[0-9]+}} src2=0 aux=0 imm=0
// BYTECODE: intrinsic {{[0-9]+}}: id=0x00010236 inputs=8 outputs=0 flags=0
// BYTECODE: intrinsic {{[0-9]+}}: id=0x00010237 inputs=10 outputs=0 flags=0
// BYTECODE: site {{[0-9]+}}: signature={{[0-9]+}} id=0x00010236 inputs=[{{[0-9]+}}, {{[0-9]+}}, [[R]], [[F]], [[O]], {{[0-9]+}}, {{[0-9]+}}, {{[0-9]+}}]
