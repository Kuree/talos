// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// A new value cancels the pending one, also where it changes only bits that lie
// outside of the operands (10.3.3, 11.5.1).
interface Bus;
  logic [3:0] a, b;
  modport m(output .o({a[5:2], b}));
endinterface
module Drive(Bus.m x, input logic [7:0] src);
  assign #5 x.o = src;
endmodule
module top;
  Bus i();
  logic [7:0] src = 0;
  Drive d(i, src);
  initial begin
    #6 src = 8'h33;
    #2 src = 8'hf3;
    #4 $display("pending %b %b", i.a[3:2], i.b);
    #2 $display("done %b %b", i.a[3:2], i.b);
  end
endmodule

// CHECK: pending 00 0000
// CHECK-NEXT: done 11 0011
