// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O3 --vpi=full --native-scheduler=generic %t/design.sv %t/plugin.so -o %t/o3
// RUN: %t/o3 | FileCheck %s
// RUN: talos -O3 --vpi=full --native-scheduler=generic -emit-llvm %t/design.sv -o - | FileCheck %s --check-prefix=GUARD --check-prefix=DYNAMIC
// RUN: talos -O3 --vpi=full --execution-tier=bytecode %t/design.sv %t/plugin.so -o %t/bytecode
// RUN: %t/bytecode | FileCheck %s
// PARTIAL: native eligibility: eligible=1 fully_eligible=0 cost_effective=1

// A foreign call may first consume VPI after clean native execution. Force
// must stop subsequent writes, release must recover current continuous/driver
// contributions, and a procedural variable retains its forced value until the
// next write. IEEE 1800-2023 10.6.2 and 38.34.
// CHECK: initial 12 12 34 read=52
// CHECK: select 3 x 5 a x
// CHECK: forced a5 a5 a5
// CHECK: release 56 56 a5
// CHECK: procedural 9a
// CHECK: unknown xxxx0101 xxxx0101 xxxx0101
// CHECK: retained xxxx0101 xxxx0101
// CHECK: recovered 12 12
// GUARD-DAG: call i32 @talos_rt_v1_native_state_bind_continuous
// GUARD-DAG: call i32 @talos_rt_v1_native_state_bind_specialization
// WASM-DAG: target triple = "wasm32-unknown-emscripten"
// Each unpacked element owns an LLVM byte slot in both planes, with the VPI
// guard and invalid-index value retained. The index directly addresses it.
// DYNAMIC: icmp ult i32 {{.*}}, 4
// DYNAMIC: getelementptr i8, ptr @__talos_state_value, i64 %
// DYNAMIC: [[VALUE:%.*]] = load i8, ptr
// DYNAMIC: trunc i8 [[VALUE]] to i4
// DYNAMIC: getelementptr i8, ptr @__talos_state_unknown, i64 %
// DYNAMIC: [[UNKNOWN:%.*]] = load i8, ptr
// DYNAMIC: trunc i8 [[UNKNOWN]] to i4

//--- design.sv
module generic_vpi_guard;
`ifdef PARTIAL
  bit clock;
  int ticks[128];
  always #1 clock = ~clock;
  for (genvar i = 0; i < 128; ++i) begin
    always @(posedge clock) ticks[i] <= ticks[i] + 1;
  end
`endif
  logic [7:0] source = 8'h12;
  wire [7:0] resolved = source;
  logic [7:0] continuous;
  assign continuous = source;
  logic [7:0] procedural = 8'h34;
  logic [3:0] choices [0:3] = '{4'h3, 4'hx, 4'h5, 4'ha};
`ifdef PARTIAL
  // A context import that may reach design state through an export reenters
  // SystemVerilog (35.5.3), so the testbench stays runtime-owned beside the
  // native island; a VPI write alone would keep it native (H.9.5, 38.34).
  import "DPI-C" context function int disturb(input int action);
  export "DPI-C" function peek;
  function int peek();
    return procedural;
  endfunction
`else
  import "DPI-C" function int disturb(input int action);
`endif
  initial begin
    #1;
    $display("initial %h %h %h read=%0d", resolved, continuous,
             procedural, disturb(0));
    $write("select");
    for (int index = disturb(0) - 52; index != 5; ++index)
      $write(" %h", choices[index]);
    $write("\n");
    if (disturb(1) != 0) $fatal(1, "force failed");
    #1 source = 8'h56;
    procedural = 8'h78;
    #1 $display("forced %h %h %h", resolved, continuous, procedural);
    if (disturb(2) != 0) $fatal(1, "release failed");
    #1 $display("release %h %h %h", resolved, continuous, procedural);
    procedural = 8'h9a;
    #1 $display("procedural %h", procedural);
    if (disturb(3) != 0) $fatal(1, "deposit failed");
    #1 $display("unknown %b %b %b", source, resolved, continuous);
    // A deposit changes visibility, not the last continuous contribution.
    if (disturb(4) != 0) $fatal(1, "continuous deposit failed");
    if (disturb(1) != 0) $fatal(1, "second force failed");
    if (disturb(2) != 0) $fatal(1, "second release failed");
    #1 $display("retained %b %b", resolved, continuous);
    source = 8'h12;
    #1;
    if (disturb(4) != 0 || disturb(1) != 0 || disturb(2) != 0)
      $fatal(1, "known contribution recovery failed");
    #1 $display("recovered %h %h", resolved, continuous);
`ifdef PARTIAL
    if (ticks[127] == 0) $fatal(1, "partial island did not run");
`endif
    $finish;
  end
endmodule

//--- plugin.c
#include "vpi_user.h"

int disturb(int action) {
  const char *names[] = {"$root.generic_vpi_guard.resolved",
                        "$root.generic_vpi_guard.continuous",
                        "$root.generic_vpi_guard.procedural"};
  if (action == 0) {
    vpiHandle handle = vpi_handle_by_name((char *)names[2], 0);
    if (!handle) return -1;
    s_vpi_value value = {vpiIntVal};
    vpi_get_value(handle, &value);
    vpi_release_handle(handle);
    return value.value.integer;
  }
  if (action == 3) {
    vpiHandle handle = vpi_handle_by_name("$root.generic_vpi_guard.source", 0);
    if (!handle) return -1;
    s_vpi_vecval bits = {0xf5, 0xf0};
    s_vpi_value value = {vpiVectorVal};
    value.value.vector = &bits;
    vpi_put_value(handle, &value, 0, vpiNoDelay);
    vpi_release_handle(handle);
    return vpi_chk_error(0) ? -1 : 0;
  }
  if (action == 4) {
    vpiHandle handle = vpi_handle_by_name((char *)names[1], 0);
    if (!handle) return -1;
    s_vpi_value value = {vpiIntVal};
    value.value.integer = 0x66;
    vpi_put_value(handle, &value, 0, vpiNoDelay);
    vpi_release_handle(handle);
    return vpi_chk_error(0) ? -1 : 0;
  }
  for (int index = 0; index != 3; ++index) {
    vpiHandle handle = vpi_handle_by_name((char *)names[index], 0);
    if (!handle) return -1;
    s_vpi_value value = {vpiIntVal};
    value.value.integer = 0xa5;
    vpi_put_value(handle, &value, 0,
                  action == 1 ? vpiForceFlag : vpiReleaseFlag);
    vpi_release_handle(handle);
    if (vpi_chk_error(0)) return -1;
  }
  return 0;
}

void (*vlog_startup_routines[])(void) = {0};

//--- wasm.sv
module retained_continuous;
  logic [7:0] source = 8'h12;
  logic [7:0] result;
  assign result = source;
  initial begin
    #1 source = 8'h34;
    #1 $display("%h", result);
  end
endmodule
