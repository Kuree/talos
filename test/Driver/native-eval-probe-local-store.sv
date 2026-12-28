// RUN: talos -O0 %s -o %t.O0
// RUN: %t.O0 | FileCheck %s
// RUN: talos -O3 %s -o %t.O3
// RUN: %t.O3 | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.2s
// RUN: %t.2s | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// A branch on an automatic array (IEEE 1800-2023 6.21) leads to a runtime
// service. The check that selects the runtime for that path before the body
// runs (4.6) follows the writes to the array, as the body does. The array has
// an odd element 3 and 5, so each rare path runs twice in eight edges.
module top;
  typedef struct { bit [7:0] a; logic [32:0] b; } cell_t;
  typedef cell_t row_t[0:7];
  bit clk;
  bit [2:0] i;
  row_t m;
  int n, w, s, c;

  // CHECK: strobe 3
  // CHECK-NEXT: strobe 5
  // CHECK-NEXT: n=8 w=2 s=2 c=2
  always @(posedge clk) begin
    automatic row_t l;
    l = m;
    n <= n + 1;
    if (l[i].a[0] | l[i ^ 1].b[1]) w <= w + $test$plusargs("none") + 1;
  end

  always @(posedge clk) begin
    automatic row_t l;
    l = m;
    if (l[i].a[0] | l[i ^ 1].b[1]) begin
      s <= s + 1;
      $strobe("strobe %0d", i);
    end
  end

  always_comb begin
    automatic row_t l;
    l = m;
    c = 0;
    for (int k = 0; k < 8; k++)
      if (l[k ^ int'(i)].a[0]) c += $test$plusargs("none") + 1;
  end

  initial begin
    foreach (m[j]) m[j].b = 0;
    m[3].a = 1;
    m[5].a = 3;
    for (int t = 0; t < 8; t++) begin
      i = 3'(t);
      #5 clk = 1;
      #5 clk = 0;
    end
    $display("n=%0d w=%0d s=%0d c=%0d", n, w, s, c);
    $finish(0);
  end
endmodule
