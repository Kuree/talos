// RUN: talos --std=1800-2023 --vpi=off -O1 -fno-lto %s -o %t
// RUN: %t | FileCheck %s --match-full-lines

// IEEE 1800-2023 20.11 leaves already executing attempts unaffected by
// assertion action control (lrm-2023.txt:42105–42127).
module top;
  bit clk, a = 1;
  int pass_kept, pass_suppressed, fail_kept, fail_suppressed, overlap;
  always #1 clk = ~clk;
  pass_on_at_start: assert property (@(posedge clk) a |=> a) pass_kept++;
  pass_off_at_start: assert property (@(posedge clk) a |=> a) pass_suppressed++;
  fail_on_at_start: assert property (@(posedge clk) a |=> !a)
    else fail_kept++;
  fail_off_at_start: assert property (@(posedge clk) a |=> !a)
    else fail_suppressed++;
  early: assert property (@(posedge clk) a |-> a) overlap++;

  initial begin
    $assertpassoff(0, pass_off_at_start);
    $assertfailoff(0, fail_off_at_start);
    #2;
    $assertpassoff(0, pass_on_at_start);
    $assertpasson(0, pass_off_at_start);
    $assertfailoff(0, fail_on_at_start);
    $assertfailon(0, fail_off_at_start);
    // The t=1 attempts survive Off. No new attempt should start at t=3.
    $assertoff(0, pass_on_at_start, pass_off_at_start,
               fail_on_at_start, fail_off_at_start);
    #2 $display("pass=%0d,%0d fail=%0d,%0d overlap=%0d", pass_kept,
                pass_suppressed, fail_kept, fail_suppressed, overlap);
    $finish;
  end
endmodule

// CHECK: pass=1,0 fail=1,0 overlap=2
