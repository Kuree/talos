// REQUIRES: upf
// RUN: talos -O3 --vpi=off --top=top --upf \
// RUN:   %S/Inputs/upf-assertion-lifecycle.upf %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1801-2018 6.55 (upf.txt:12184–12196,12211–12239) and
// IEEE 1800-2023 20.11 (lrm-2023.txt:42065–42075,42096–42099).
`timescale 1ns/1ns

module child_checker(input bit clk, start, result, output int passed, failed);
  always @(posedge clk)
    if (start) begin
      check_child: assert (result) passed++; else failed++;
    end
endmodule

module top;
  timeunit 1ns;
  timeprecision 1ns;
  bit clk, start, result, pause, also_pause;
  int s_pass, s_fail, r_pass, r_fail, k_pass, k_fail, keep_pass, keep_fail;
  int child_pass, child_fail;
  child_checker child(clk, start, result, child_pass, child_fail);

  suspended: assert property (@(posedge clk) start |-> ##2 result)
    s_pass++; else s_fail++;
  resettable: assert property (@(posedge clk) start |-> ##2 result)
    r_pass++; else r_fail++;
  killed: assert property (@(posedge clk) start |-> ##2 result)
    k_pass++; else k_fail++;
  excluded: assert property (@(posedge clk) start |-> ##2 result)
    keep_pass++; else keep_fail++;

  task tick(bit starts, bit succeeds);
    start = starts;
    result = succeeds;
    #1 clk = 1;
    #1 clk = 0;
  endtask

  task counts(string label);
    $write("%s suspend=%0d/%0d reset=%0d/%0d kill=%0d/%0d",
           label, s_pass, s_fail, r_pass, r_fail, k_pass, k_fail);
    $display(" excluded=%0d/%0d child=%0d/%0d",
             keep_pass, keep_fail, child_pass, child_fail);
  endtask

  initial begin
    $assertvacuousoff;
    tick(1, 0);
    pause = 1;
    tick(1, 0);
    tick(0, 1);
    tick(0, 0);
    counts("active");
    also_pause = 1;
    #1 pause = 0;
    $asserton(0, suspended);
    tick(1, 1);
    tick(0, 1);
    tick(0, 1);
    counts("overlap");
    $asserton(0, killed);
    also_pause = 0;
    tick(1, 1);
    tick(0, 1);
    tick(0, 0);
    counts("released");
    pause = 1;
    tick(1, 1);
    tick(0, 1);
    tick(0, 1);
    counts("reactivated");
    $finish;
  end
endmodule

// CHECK: active suspend=1/0 reset=0/0 kill=0/0 excluded=1/1 child=0/2
// CHECK-NEXT: overlap suspend=1/0 reset=1/0 kill=0/0 excluded=2/1 child=0/2
// CHECK-NEXT: released suspend=1/1 reset=1/1 kill=0/1 excluded=2/2 child=1/2
// CHECK-NEXT: reactivated suspend=1/1 reset=1/1 kill=0/1 excluded=3/2 child=2/2
