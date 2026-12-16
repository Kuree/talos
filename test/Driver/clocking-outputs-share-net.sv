// RUN: talos -O0 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 14.16: each clocking output drives its net through a driver
// of its own, and the last drive of each output wins. Two blocks with outputs
// on one net, driven from one process: equal values resolve to that value,
// different ones to x.

interface ifc(input bit clk);
  wire [3:0] q;
  clocking cb @(posedge clk);
    output o = q;
  endclocking
  clocking cb2 @(posedge clk);
    output q;
  endclocking
endinterface

module top;
  bit clk;
  ifc i0(clk);
  always #5 clk = ~clk;
  initial begin
    @(i0.cb);
    i0.cb.o <= 4'h1;
    @(i0.cb);
    i0.cb.o <= 4'h2;
    @(i0.cb);
    i0.cb2.q <= 4'h2;
    @(i0.cb);
    i0.cb2.q <= 4'h3;
  end
  initial begin
    #6 $display("6: %b", i0.q);
    #10 $display("16: %b", i0.q);
    #10 $display("26: %b", i0.q);
    #10 $display("36: %b", i0.q);
    $finish;
  end
endmodule

// CHECK: 6: 0001
// CHECK-NEXT: 16: 0010
// CHECK-NEXT: 26: 0010
// CHECK-NEXT: 36: 001x
