// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// A disable condition that is true at any time until an attempt ends disables
// it, also for no longer than an instant of the time step that calls $finish
// (IEEE 1800-2023 16.12). No other process that the pulse wakes runs, and an
// attempt with another disable condition is reported as unfinished.
module top;
  bit clk, rst, other, go;
  int cycles, woken;

  a_eventually: assert property (@(posedge clk) disable iff (rst)
    s_eventually go) else $display("eventually failed");
  a_range: assert property (@(posedge clk) disable iff (rst)
    strong(##[1:100] go)) else $display("range failed");
  a_other: assert property (@(posedge clk) disable iff (other)
    cycles == 0 |-> s_eventually go) else $display("other failed");

  always #5 clk = ~clk;
  always @(posedge rst) woken++;
  always @(posedge clk) begin
    cycles <= cycles + 1;
    if (cycles == 20) begin
      rst = 1;
      rst = 0;
      $finish(0);
    end
  end

  // CHECK-NOT: failed
  // CHECK: other failed
  // CHECK-NEXT: final 20 0
  // CHECK-NOT: failed
  final begin
    rst = 1;
    $display("final %0d %0d", cycles, woken);
  end
endmodule
