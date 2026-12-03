// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O3 --vpi=full %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s --match-full-lines

// A driver that re-evaluates behind a runtime override is not a value change
// of the net (IEEE 1800-2023 10.6.2, 38.34), so it must not wake @(w) or
// @(masked) (9.4.2). The plugin forces w at 12 while cnt keeps counting, puts
// 77 on masked at 32 while its driver keeps the value 01, and releases w at
// 42, which is a value change of w.
// CHECK: t=10 masked=01 w=01 masked_wakes=0 w_wakes=1
// CHECK-NEXT: t=20 masked=01 w=ee masked_wakes=0 w_wakes=2
// CHECK-NEXT: t=30 masked=01 w=ee masked_wakes=0 w_wakes=2
// CHECK-NEXT: t=40 masked=77 w=ee masked_wakes=1 w_wakes=2
// CHECK-NEXT: release w=4
// CHECK-NEXT: t=50 masked=77 w=05 masked_wakes=1 w_wakes=4
// CHECK-NEXT: t=60 masked=77 w=06 masked_wakes=1 w_wakes=5

//--- design.sv
module top;
  bit clk = 0;
  always #5 clk = !clk;
  logic [7:0] cnt = 8'h00, r = 8'h11;
  always_ff @(posedge clk) begin
    cnt <= cnt + 8'h01;
    r <= r + 8'h10;
  end
  wire [7:0] w = cnt;
  wire [7:0] masked = r & 8'h0f;
  int w_wakes = 0, masked_wakes = 0;
  always @(w) if ($time > 0) w_wakes++;
  always @(masked) if ($time > 0) masked_wakes++;
  always @(negedge clk)
    $display("t=%0t masked=%h w=%h masked_wakes=%0d w_wakes=%0d", $time,
             masked, w, masked_wakes, w_wakes);
  initial #63 $finish;
endmodule

//--- plugin.c
#include "vpi_user.h"

static void put(const char *name, PLI_INT32 bits, PLI_INT32 flags) {
  s_vpi_vecval vector = {bits, 0};
  s_vpi_value value = {vpiVectorVal};
  value.value.vector = &vector;
  vpi_put_value(vpi_handle_by_name((PLI_BYTE8 *)name, 0), &value, 0, flags);
}

static PLI_INT32 forceW(p_cb_data data) {
  (void)data;
  put("top.w", 0xee, vpiForceFlag);
  return 0;
}

static PLI_INT32 putMasked(p_cb_data data) {
  (void)data;
  put("top.masked", 0x77, vpiNoDelay);
  return 0;
}

static PLI_INT32 releaseW(p_cb_data data) {
  (void)data;
  s_vpi_value value = {vpiIntVal};
  vpi_put_value(vpi_handle_by_name((PLI_BYTE8 *)"top.w", 0), &value, 0,
                vpiReleaseFlag);
  vpi_printf("release w=%d\n", (int)value.value.integer);
  return 0;
}

static void after(PLI_UINT32 delay, PLI_INT32 (*routine)(p_cb_data)) {
  s_vpi_time time = {vpiSimTime, 0, delay, 0};
  s_cb_data callback = {cbAfterDelay, routine, 0, &time, 0, 0, 0};
  vpi_register_cb(&callback);
}

static PLI_INT32 start(p_cb_data data) {
  (void)data;
  after(12, forceW);
  after(32, putMasked);
  after(42, releaseW);
  return 0;
}

static void startup(void) {
  s_cb_data callback = {cbStartOfSimulation, start, 0, 0, 0, 0, 0};
  vpi_register_cb(&callback);
}

void (*vlog_startup_routines[])(void) = {startup, 0};
