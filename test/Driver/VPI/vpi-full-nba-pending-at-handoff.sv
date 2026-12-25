// RUN: talos --vpi=full -O0 %s -o %t.x
// RUN: %t.x | FileCheck %s
// RUN: talos --vpi=full -O3 %s -o %t.x
// RUN: %t.x | FileCheck %s

// The deferred assertion makes the runtime finish the time step, and then the
// generated schedule goes on. The assignment that the clocked block has made
// before belongs to this time step (IEEE 1800-2023 4.4.2.4, 10.4.2, 16.4.2).
// It took place one clock later.
module top;
  bit s, go, x, q, u, v, seen, clk;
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
  int a;
  always #2 clk = ~clk;
  always @(posedge clk) begin
    a <= a + 1;
    assert #0 (a > 100) else $display("report %0d", a);
  end
  initial begin
    #2 go = 1;
    // CHECK: report 0
    // CHECK-NEXT: a=1
    #1 $display("a=%0d", a);
    // CHECK-NEXT: report 1
    // CHECK-NEXT: a=2
    #4 $display("a=%0d", a);
    $finish(0);
  end
endmodule
