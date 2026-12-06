// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: timeout 600 %target_clang -fPIC -shared -nostdlib -I%resource_dir/include %t/plugin.c -o %t/plugin.so
// RUN: timeout 600 talos -O3 --execution-tier=native --vpi=read --mlir-timing %t/design.sv %t/plugin.so -o %t/sim 2> %t/plan
// RUN: FileCheck %s --check-prefix=PLAN < %t/plan
// RUN: timeout 300 %t/sim | FileCheck %s

// Under --vpi=read the four assertions share one Observed process whose resume
// reads rst in place and samples the bus from the Preponed snapshot in place.
// A disable condition reads current values (IEEE 1800-2023 16.12,
// lrm-2023.txt:28829-28830); every other operand is sampled in Preponed
// (16.5.1, lines 25485-25491). The NBAs at each edge make the two differ:
// at 5 rst is X when sampled but 0 when x and z test it, and bus[67:60] is
// sampled 0 though it holds a5. At 15 the sampled slice is a5 and rst is z;
// at 25 and 35 rst is X. The slice lies inside the whole sampled bus, so it
// straddles a snapshot word. The z pulse at 30 preempts m's attempt from 25,
// which a disable condition true at any time in the attempt does (16.12,
// lines 28807-28810); its attempts from 5 and 15 end disabled by the z at 15.
// PLAN: talos observed kernel: __talos_observed_{{[0-9_]+}} members=4
// PLAN: talos fused Observed resume: loads={{[0-9]+}} direct=1 sampled=[[N:[0-9]+]] fixed=[[N]]
// CHECK: x pass=1 fail=1 z pass=3 fail=0 m pass=0 fail=0 w pass=3 fail=1

//--- plugin.c
#include "vpi_user.h"
void (*vlog_startup_routines[])(void) = {0};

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
  int xp, xf, zp, zf, mp, mf, wp, wf;
  ax: assert property (@(posedge clk) disable iff (rst === 1'bx)
                       bus[67:60] == 8'h00) xp++; else xf++;
  az: assert property (@(posedge clk) disable iff (rst === 1'bz)
                       bus[67:60] == 8'h00) zp++; else zf++;
  am: assert property (@(posedge clk) disable iff (rst === 1'bz)
                       ##1 1'b1) mp++; else mf++;
  aw: assert property (@(posedge clk) bus == '0) wp++; else wf++;
  always #5 clk = ~clk;
  initial begin
    @(posedge clk) r <= 1'b0; q[67:60] <= 8'ha5;
    @(posedge clk) r <= 1'bz; q[67:60] <= 8'h00;
    @(posedge clk) r <= 1'bx;
    #5 r = 1'bz;
    #1 r = 1'bx;
    @(posedge clk) #1;
    $display("x pass=%0d fail=%0d z pass=%0d fail=%0d m pass=%0d fail=%0d w pass=%0d fail=%0d",
             xp, xf, zp, zf, mp, mf, wp, wf);
    $finish;
  end
endmodule
