// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib -I%resource_dir/include %t/plugin.c -o %t/plugin.so
// RUN: talos -O3 --execution-tier=native --vpi=read --mlir-timing %t/design.sv %t/plugin.so -o %t/sim 2> %t/plan
// RUN: FileCheck %s --check-prefix=PLAN < %t/plan
// RUN: %t/sim | FileCheck %s

// Under --vpi=read the five assertions share one Observed process whose resume
// samples the bus from the Preponed snapshot in place. A disable condition
// reads current values (IEEE 1800-2023 16.12, lrm-2023.txt:28829-28830), and
// $sampled in one asks for the sampled value instead (16.9.3,
// lrm-2023.txt:26899-26902); every other operand is sampled in Preponed
// (16.5.1, lrm-2023.txt:25485-25491). The NBAs at each edge make the two
// differ: at 5 rst is X when sampled but 0 when x and z test it, and bus[67:60]
// is sampled 0 though it holds a5. At 15 the sampled slice is a5 and rst is z;
// at 25 and 35 rst is X. The slice lies inside the whole sampled bus, so it
// straddles a snapshot word. The z pulse at 30 preempts m's attempt from 25,
// which a disable condition true at any time in the attempt does (16.12,
// lrm-2023.txt:28807-28810); its attempts from 5 and 15 end disabled by the z
// at 15. s tests the Preponed rst: X at 5, 0 at 15, z at 25 and X at 35.
// The plugin watches rst throughout, so the runtime keeps its own copy of the
// state while the resume runs, and its vpi_put_value to q, which --vpi=read
// refuses, leaves every result unchanged.
// PLAN: talos observed kernel: __talos_observed_{{[0-9_]+}} members=5
// PLAN: talos fused Observed resume: loads={{[0-9]+}} in_place={{[0-9]+}} sampled=[[N:[0-9]+]] in_snapshot=[[N]] stale_markers=0
// CHECK: put refused: VPI mutation requires --vpi=full
// CHECK-NEXT: rst 5 0
// CHECK-NEXT: rst 15 z
// CHECK-NEXT: rst 25 x
// CHECK-NEXT: rst 30 z
// CHECK-NEXT: rst 31 x
// CHECK-NEXT: x pass=1 fail=1 z pass=3 fail=0 m pass=0 fail=0 w pass=3 fail=1 s pass=2 fail=1

//--- plugin.c
#include "vpi_user.h"

static vpiHandle q;

static PLI_INT32 changed(p_cb_data data) {
  if (data->time->low == 0)
    return 0;
  if (data->time->low == 5) {
    s_vpi_vecval words[3] = {{~0u, 0}, {~0u, 0}, {~0u, 0}};
    s_vpi_value ones = {.format = vpiVectorVal, .value.vector = words};
    s_vpi_error_info error;
    if (!vpi_put_value(q, &ones, 0, vpiNoDelay) && vpi_chk_error(&error))
      vpi_printf("put refused: %s\n", error.message);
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
