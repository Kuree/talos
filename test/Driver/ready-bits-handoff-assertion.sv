// RUN: %talos -O3 --vpi=full %s -o %t.full
// RUN: %t.full | FileCheck %s --match-full-lines
// RUN: %talos -O3 --vpi=off %s -o %t.off
// RUN: %t.off | FileCheck %s --match-full-lines

// Two always_comb blocks wake each other and both read go, which a clocked
// block with a deferred assertion changes. Each block sees the last value in
// the time step of the change (IEEE 1800-2023 9.2.2.2, 9.4.2), also when one of
// them stands at an Active handoff then (4.7).

// CHECK: step 1 0001 1
// CHECK: step 2 0000 0
// CHECK: step 3 0001 1
// CHECK: step 4 0000 0
module top;
  bit clk, go, s, x, q, u, v, seen;
  int n;
  always #2 clk = ~clk;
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
  always @(posedge clk) begin
    n++;
    go = ~go;
    assert #0 (n < 0) else $write("");
  end
  initial begin
    #1;
    repeat (4) begin
      #2 $display("step %0d %b%b%b%b %b", n, x, q, v, seen, u);
      #2;
    end
    $finish(0);
  end
endmodule
