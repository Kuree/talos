// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// Each instance drives one bit of the part-select (23.3.3.5, 28.3.6).
interface Bus;
  wire [1:0] a, b, c, d;
  modport out(output .p({a, b, c, d}));
endinterface

module Leaf(output logic y, input bit d);
  always_comb y = d;
endmodule
module Drive(Bus.out x, input bit [7:0] d);
  buf g[3:0](x.p[7:4], d[7:4]);
  Leaf u[3:0](x.p[3:0], d[3:0]);
endmodule
module top;
  Bus i();
  bit [7:0] d = 8'h6d;
  Drive drive(i, d);
  initial begin
    #2 $display("%h", {i.a, i.b, i.c, i.d});
    d = ~d;
    #2 $display("%h", {i.a, i.b, i.c, i.d});
  end
endmodule

// CHECK: 6d
// CHECK-NEXT: 92
