// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// The input of a clocking block changes when that block samples it, and an event
// control may wait for that change (IEEE 1800-2023 14.10, 14.13). So may the
// clocking event of another clocking block (14.3).

// CHECK: 25 c2 1
// CHECK-NEXT: 45 c2 3
// CHECK-NEXT: 65 c2 5
// CHECK-NEXT: 85 c2 7
// CHECK-NEXT: '{4, 1, 2, 8, 4, 4, 0, 0} '{0, 1, 7, 0}

interface ifc (input bit clk);
  logic r;
  int d;
  clocking cb @(posedge clk);
    input r;
  endclocking
  clocking c2 @(posedge cb.r);
    input d;
  endclocking
endinterface

module top;
  bit clk, x, en = 1;
  int a, n[8], m[4];
  logic [3:0] bus;
  always #5 clk = !clk;
  ifc i (clk);
  virtual ifc v = i;
  clocking cb @(posedge clk);
    input #0 x, bus;
    input inv = !x;
  endclocking
  clocking c2 @(posedge cb.x);
    input #0 a;
  endclocking
  clocking c3 @(negedge cb.x iff en);
    output #1 o = m[1];
  endclocking
  clocking c4 @(posedge cb.bus[1]);
    input a;
  endclocking
  clocking c5 @(posedge cb.inv or posedge cb.x);
    input a;
  endclocking
  always @(c2) begin
    n[0]++;
    $display("%0t c2 %0d", $time, c2.a);
  end
  always @(c3) begin
    n[1]++;
    c3.o <= n[1];
  end
  always @(c4) n[2]++;
  always @(c5) n[3]++;
  always @(v.c2) begin
    n[4]++;
    m[2] = v.c2.d;
  end
  always @(posedge v.cb.r) n[5]++;
  initial begin
    for (int k = 0; k < 8; k++) begin
      @(negedge clk);
      a = k;
      x = k[0];
      i.r = k[0];
      i.d = k;
      bus = k;
      if (k == 4) en = 0;
    end
    @(negedge clk) $display("%p %p", n, m);
    $finish(0);
  end
endmodule
