// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib -I%resource_dir/include %t/plugin.c -o %t/plugin.so
// RUN: talos -O3 --execution-tier=native --vpi=full --mlir-timing %t/design.sv %t/plugin.so -o %t/sim 2> %t/plan
// RUN: FileCheck %s --check-prefix=PLAN --implicit-check-not='talos fused Observed resume' < %t/plan
// RUN: %t/sim | FileCheck %s

// The design of vpi-read-observed-resume.sv under --vpi=full, where its five
// assertions still share one Observed process but its resume keeps the
// checked reads. When rst turns z at 30, the plugin deposits 3c into the slice of
// q (vpi_put_value with vpiNoDelay, IEEE 1800-2023 38.34,
// lrm-2023.txt:73564): the current bus changes while the sampled one keeps
// its Preponed value until the next edge (16.5.1, lrm-2023.txt:25485-25491),
// where z, w and s fail on it and x is disabled.
// PLAN: talos observed kernel: __talos_observed_{{[0-9_]+}} members=5
// CHECK: rst 5 0
// CHECK-NEXT: rst 15 z
// CHECK-NEXT: rst 25 x
// CHECK-NEXT: rst 30 z
// CHECK-NEXT: rst 31 x
// CHECK-NEXT: x pass=1 fail=1 z pass=2 fail=1 m pass=0 fail=0 w pass=2 fail=2 s pass=1 fail=2

//--- plugin.c
#include "vpi_user.h"

static vpiHandle q;

static PLI_INT32 changed(p_cb_data data) {
  if (data->time->low == 0)
    return 0;
  if (data->time->low == 30) {
    s_vpi_vecval words[3] = {{0, 0}, {0xc0000000u, 0}, {0x3, 0}};
    s_vpi_value slice = {.format = vpiVectorVal, .value.vector = words};
    vpi_put_value(q, &slice, 0, vpiNoDelay);
  }
  vpi_printf("rst %u %s\n", data->time->low, data->value->value.str);
  return 0;
}

static PLI_INT32 start(p_cb_data data) {
  (void)data;
  q = vpi_handle_by_name("top.q", 0);
  static s_vpi_time time = {.type = vpiSimTime};
  static s_vpi_value value = {.format = vpiBinStrVal};
  s_cb_data callback = {.reason = cbValueChange, .cb_rtn = changed,
                        .obj = vpi_handle_by_name("top.rst", 0),
                        .time = &time, .value = &value};
  vpi_register_cb(&callback);
  return 0;
}

static void startup(void) {
  s_cb_data callback = {.reason = cbStartOfSimulation, .cb_rtn = start};
  vpi_register_cb(&callback);
}

void (*vlog_startup_routines[])(void) = {startup, 0};

//--- design.sv
module top;
  timeunit 1ns; timeprecision 1ns;
  bit clk;
  logic r = 1'bx;
  wire rst;
  assign rst = r;
  logic [95:0] q = '0;
  wire [95:0] bus;
  assign bus = q;
  int xp, xf, zp, zf, mp, mf, wp, wf, sp, sf;
  ax: assert property (@(posedge clk) disable iff (rst === 1'bx)
                       bus[67:60] == 8'h00) xp++; else xf++;
  az: assert property (@(posedge clk) disable iff (rst === 1'bz)
                       bus[67:60] == 8'h00) zp++; else zf++;
  am: assert property (@(posedge clk) disable iff (rst === 1'bz)
                       ##1 1'b1) mp++; else mf++;
  aw: assert property (@(posedge clk) bus == '0) wp++; else wf++;
  as: assert property (@(posedge clk) disable iff ($sampled(rst) === 1'bz)
                       bus[67:60] == 8'h00) sp++; else sf++;
  always #5 clk = ~clk;
  initial begin
    @(posedge clk) r <= 1'b0; q[67:60] <= 8'ha5;
    @(posedge clk) r <= 1'bz; q[67:60] <= 8'h00;
    @(posedge clk) r <= 1'bx;
    #5 r = 1'bz;
    #1 r = 1'bx;
    @(posedge clk) #1;
    $display("x pass=%0d fail=%0d z pass=%0d fail=%0d m pass=%0d fail=%0d w pass=%0d fail=%0d s pass=%0d fail=%0d",
             xp, xf, zp, zf, mp, mf, wp, wf, sp, sf);
    $finish;
  end
endmodule
