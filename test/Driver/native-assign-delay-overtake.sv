// RUN: talos -O2 --vpi=off %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// The delay of an assignment to a vector applies to the whole value. The
// first value, 00, would arrive at 10 (at 5 on later). A change at 2 whose
// value arrives first, or at the same time, replaces it (IEEE 1800-2023
// 10.3.3). Otherwise the first value arrives as well, before the new one.
module top;
  logic [1:0] d = 0;
  wire [1:0] #(1,10) declared = d;
  wire [1:0] assigned, tied, later;
  assign #(1,10) assigned = d;
  assign #(8,10) tied = d;
  assign #(6,5) later = d;
  int zeros = 0;
  always @(tied) if (tied === 0) zeros++;
  initial begin
    #2 d = 1;
    #4 $display("first %b %b %b %b", declared, assigned, tied, later);
    #5 $display("final %b %b %b %b zeros=%0d", declared, assigned, tied,
                later, zeros);
    #20 $display("held %b %b %b %b", declared, assigned, tied, later);
    $finish;
  end
endmodule

// CHECK: first 01 01 zz 00
// CHECK-NEXT: final 01 01 01 01 zeros=0
// CHECK-NEXT: held 01 01 01 01
