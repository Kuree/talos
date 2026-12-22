// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// A clocking event samples every input of its block (IEEE 1800-2023 14.13).
// What the change of one input wakes may cause the next clocking event before
// time advances. The change of every other input at the first event is still
// seen, also when the second event samples the old value again.
interface ifc(input bit clk);
  logic [3:0] a = 0;
  int b = 0;
  bit [40:0] c = 0;
  bit enable = 1;
  clocking cb @(clk iff enable);
    input #0 a, b, c;
  endclocking
endinterface

module top;
  bit clk0, clk1;
  ifc i0(clk0), i1(clk1);
  virtual ifc v = i1;
  event e;
  logic [7:0] x = 0, y = 0;
  clocking ce @(e);
    input #0 x, y;
  endclocking
  bit again0, again1, againE;
  int a0, b0, c0, a1, b1, c1, nx, ny;

  always @(i0.cb.b) begin
    b0++;
    if (again0) begin
      again0 = 0;
      i0.a = 0;
      i0.c = 0;
      clk0 = !clk0;
    end
  end
  always @(i0.cb.a) a0++;
  always @(i0.cb.c) c0++;

  always @(v.cb.c) begin
    c1++;
    if (again1) begin
      again1 = 0;
      i1.a = 0;
      i1.b = 0;
      clk1 = !clk1;
    end
  end
  always @(v.cb.a) a1++;
  always @(v.cb.b) b1++;

  always @(ce.x) begin
    nx++;
    if (againE) begin
      againE = 0;
      y = 0;
      ->e;
    end
  end
  always @(ce.y) ny++;

  initial begin
    #1 clk0 = 1;
    clk1 = 1;
    ->e;
    #1 {a0, b0, c0, a1, b1, c1, nx, ny} = '0;
    {again0, again1, againE} = '1;
    i0.a = 5;
    i0.b = 6;
    i0.c = 7;
    clk0 = 0;
    // CHECK: 2 1 2
    #1 $display("%0d %0d %0d", a0, b0, c0);
    i1.a = 5;
    i1.b = 6;
    i1.c = 7;
    clk1 = 0;
    // CHECK: 2 2 1
    #1 $display("%0d %0d %0d", a1, b1, c1);
    x = 1;
    y = 2;
    ->e;
    // CHECK: 1 2
    #1 $display("%0d %0d", nx, ny);
    $finish(0);
  end
endmodule
