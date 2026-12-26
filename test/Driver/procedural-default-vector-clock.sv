// RUN: talos -O3 %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// The delays prevent inference from the procedure. Its assertion uses the
// default clock, whose posedge is on the rightmost bit (16.14.6, 9.4.2).
module top;
  bit [0:3] clk;
  bit ok;
  int pass_time, fail_time;

  default clocking cb @(posedge clk);
  endclocking

  initial begin
    #5 clk[0] = 1;
    assert property (ok) pass_time = $time;
    else fail_time = $time;
    #5 ok = 1;
    #5 clk[3] = 1;
    #1 $display("pass=%0d fail=%0d", pass_time, fail_time);
  end
  // CHECK: pass=15 fail=0
endmodule
