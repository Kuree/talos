// RUN: talos -O3 %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// Overhang must not reach the adjacent member (11.5.1).
typedef struct packed {logic [1:0] h,l;} pair_t;
module dut(input wire a, input int i, output pair_t y=0, z=0);
  always @(posedge a) begin
    y.l[i+:2] <= #1 3;
    z.l[i+:2] = 3;
    y.h[i-2+:2] <= #1 2;
    z.h[i-2+:2] = 2;
  end
  specify
    (a *> y)=4;
    (a *> z)=4;
  endspecify
endmodule
module top;
  bit a;
  int i=1;
  wire [3:0] y,z;
  dut u(a,i,y,z);
  initial begin
    #5 a=1;
    #2 i=0;
    #5 $display("%b %b",y,z);
  end
endmodule

// CHECK: 0110 0110
