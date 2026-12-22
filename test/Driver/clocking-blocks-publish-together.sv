// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// Every clocking block whose event occurs samples in the same Observed region
// (IEEE 1800-2023 14.13, 4.4.2.5). What the change of an input of one block
// wakes may cause the next event of another block, which still reports every
// change of its first sample.
interface ifc(input bit clk);
  int a = 0, b = 0, c = 0;
  bit enable = 1;
  clocking cb @(clk iff enable);
    input #0 a, b, c;
  endclocking
endinterface

module top;
  bit clk0, clk1;
  ifc i0(clk0), i1(clk1);
  virtual ifc v = i1;
  bit again0, again1;
  int a0, b0, c0, a1, b1, c1;

  // Each block takes back two inputs of the other and clocks it again.
  always @(i0.cb.b) begin
    b0++;
    if (again0) begin
      again0 = 0;
      i1.a = 0;
      i1.b = 0;
      clk1 = !clk1;
    end
  end
  always @(i0.cb.a) a0++;
  always @(i0.cb.c) c0++;

  always @(v.cb.c) begin
    c1++;
    if (again1) begin
      again1 = 0;
      i0.a = 0;
      i0.c = 0;
      clk0 = !clk0;
    end
  end
  always @(v.cb.a) a1++;
  always @(v.cb.b) b1++;

  initial begin
    #1 {clk0, clk1} = '1;
    #1 {a0, b0, c0, a1, b1, c1} = '0;
    {again0, again1} = '1;
    i0.a = 5; i0.b = 6; i0.c = 7;
    i1.a = 5; i1.b = 6; i1.c = 7;
    {clk0, clk1} = '0;
    // CHECK: 2 1 2
    #1 $display("%0d %0d %0d", a0, b0, c0);
    // CHECK: 2 2 1
    $display("%0d %0d %0d", a1, b1, c1);
    $finish(0);
  end
endmodule
