// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// A drive that executes in the time step of the clocking event belongs to that
// event, also where a task or a loop makes it, and an output skew of the other
// edge counts from there (IEEE 1800-2023 14.4, 14.16).
module top;
  bit clk;
  logic [7:0] s, t;
  always #5 clk = !clk;
  clocking cb @(posedge clk);
    output negedge s;
    output #1 t;
  endclocking
  always @(s) $display("%0t s=%0d", $time, s);
  always @(t) $display("%0t t=%0d", $time, t);
  task drive(input int v);
    cb.s <= v;
    cb.t <= v;
  endtask
  initial begin
    // CHECK: 6 t=1
    // CHECK-NEXT: 10 s=1
    @(cb);
    drive(1);
    // CHECK-NEXT: 16 t=2
    // CHECK-NEXT: 20 s=2
    @(cb);
    drive(2);
    // A drive between the events waits for the next one.
    // CHECK-NEXT: 26 t=3
    // CHECK-NEXT: 30 s=3
    #2 drive(3);
    #14 $finish(0);
  end
endmodule
