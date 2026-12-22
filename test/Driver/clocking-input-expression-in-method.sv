// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// A class method reads a clocking input that is an expression, and one of a
// block whose event has an iff condition, through a virtual interface property
// or by its hierarchical name (IEEE 1800-2023 14.3, 14.13, 25.9).
interface ifc(input bit clk);
  logic [7:0] a = 0;
  logic [7:0] own = 8'h10;
  bit en = 1;
  clocking c1 @(posedge clk iff en);
    input a;
    input #1step x = a + own;
  endclocking
endinterface
module top;
  bit clk;
  ifc i0(clk), i1(clk);
  class driver;
    virtual ifc v;
    task show();
      @(v.c1);
      $display("%h %h %h", v.c1.a, v.c1.x, i0.c1.x);
    endtask
  endclass
  driver d = new;
  initial #2 forever #5 clk = !clk;
  initial begin
    i0.a = 1;
    i1.a = 2;
    d.v = i0;
    // CHECK: 01 11 11
    d.show();
    #1 d.v = i1;
    i1.own = 8'h20;
    // CHECK-NEXT: 02 22 11
    d.show();
    $finish(0);
  end
endmodule
