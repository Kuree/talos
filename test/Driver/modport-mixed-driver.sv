// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// Each select drives the variable alone (11.5.1, 25.5.4).
interface Bus;
  logic [3:0] a, c;
  wire [3:0] b;
  uwire [3:0] u;
  modport out(output .p({a, b}), .q({c, u}));
endinterface
module Drive(Bus.out x, input bit [3:0] d);
  assign x.p[7:4] = d;
  assign x.q[7:4] = ~d;
endmodule
module top;
  Bus i();
  bit [3:0] d = 5;
  Drive drive(i, d);
  assign i.b = ~d;
  assign i.u = d;
  initial begin
    #2 $display("%h %h", {i.a, i.b}, {i.c, i.u});
    d = ~d;
    #2 $display("%h %h", {i.a, i.b}, {i.c, i.u});
  end
endmodule

// CHECK: 5a a5
// CHECK-NEXT: a5 5a
