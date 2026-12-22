// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// A clocking event samples every input of its block (IEEE 1800-2023 14.13).
// What waits for one input finds the new samples of the others, and a list of
// inputs that change together is one event. What a change wakes can cause the
// clocking event again at once, and every input then has its second sample.
interface ifc(input bit clk);
  logic [3:0] a = 0, b = 0, c = 0;
  clocking cb @(posedge clk);
    input a, b, c;
  endclocking
  always @(posedge clk) begin
    a <= a + 1;
    b <= b + 1;
    c <= c + 1;
  end
endinterface

module top;
  bit clk;
  always #5 clk = !clk;
  ifc i(clk);
  virtual ifc vi = i;
  int list, virtualList;
  event again;
  logic [3:0] d = 0, e = 0;
  clocking twice @(again);
    input #0 d, e;
  endclocking
  // CHECK-NOT: differ
  initial #6 wait (i.cb.a != i.cb.b) $display("a and b differ");
  initial #6 wait (i.cb.b != i.cb.c) $display("b and c differ");
  initial #6 wait (vi.cb.c != vi.cb.a) $display("c and a differ");
  initial forever @(i.cb.a or i.cb.b or i.cb.c) list++;
  initial forever @(vi.cb.c, vi.cb.b, vi.cb.a) virtualList++;
  initial begin
    @(i.cb.a);
    // CHECK: 5 0 0 0
    $display("%0t %h %h %h", $time, i.cb.a, i.cb.b, i.cb.c);
    @(i.cb.c);
    // CHECK: 15 1 1 1
    $display("%0t %h %h %h", $time, i.cb.a, i.cb.b, i.cb.c);
    @(vi.cb.a);
    // CHECK: 25 2 2 2
    $display("%0t %h %h %h", $time, vi.cb.a, vi.cb.b, vi.cb.c);
    @(vi.cb.b);
    // CHECK: 35 3 3 3
    $display("%0t %h %h %h", $time, vi.cb.a, vi.cb.b, vi.cb.c);
    // CHECK: 4 4
    #1 $display("%0d %0d", list, virtualList);
    d = 1;
    e = 1;
    ->again;
    @(twice.e);
    d = 2;
    e = 2;
    ->again;
    // CHECK: 2 2
    #1 $display("%h %h", twice.d, twice.e);
    d = 3;
    e = 3;
    ->again;
    @(twice.d);
    d = 4;
    e = 4;
    ->again;
    // CHECK: 4 4
    #1 $display("%h %h", twice.d, twice.e);
    $finish(0);
  end
endmodule
