// RUN: talos --vpi=full -O0 %s -o %t.x
// RUN: %t.x | FileCheck %s
// RUN: talos --vpi=full -O3 %s -o %t.x
// RUN: %t.x | FileCheck %s

// The deferred assertion makes the runtime finish the time step, in which
// generated code still executes the second assignment. Both take place before
// a process that waits for the variable goes on (IEEE 1800-2023 4.6(b),
// 10.4.2). It ran between them.
module top;
  bit s, go, x, q, u, v, seen, clk, kick;
  always_comb begin
    x = 0;
    if (s) x = 1;
    u = q ^ go;
  end
  always_comb begin
    q = 0;
    if (s) q = 1;
    v = x;
    seen = go;
  end
  bit [7:0] a, sampled;
  int wakes;
  always #2 clk = ~clk;
  always @(posedge clk) begin
    a <= 8'hf9;
    assert #0 (1) $display("report %h", a);
  end
  always @(posedge kick) a[3:0] <= 5;
  always @(a) begin
    wakes++;
    if (wakes == 1) sampled = a;
  end
  initial begin
    #2 go = 1;
    #0 kick = 1;
    // CHECK: early 00
    #0 $display("early %h", a);
    // CHECK-NEXT: report 00
    // CHECK-NEXT: past f5 sample=f5 wakes=1
    #1 $display("past %h sample=%h wakes=%0d", a, sampled, wakes);
    $finish(0);
  end
endmodule
