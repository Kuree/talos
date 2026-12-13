// RUN: talos -O3 --vpi=off %s -o %t
// RUN: %t | FileCheck %s --match-full-lines

module top;
  logic [1:0] src = 'z;
  wire [1:0] vec;
  wire #6 net_bit;
  wire scalar;
  assign #6 vec = src;
  assign net_bit = src[0];
  assign #6 scalar = src[0];

  initial begin
    #20 src = 2'b00;
    #1 src = 2'b11;
    #5 $strobe("first %b %b %b", vec, net_bit, scalar);
    #1 $strobe("final %b %b %b", vec, net_bit, scalar);
  end
endmodule

// CHECK: first zz z z
// CHECK-NEXT: final 11 1 1
