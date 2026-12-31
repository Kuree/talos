// RUN: not talos %s -o %t 2>&1 | FileCheck %s

// A force names whole variables and nets or bits of a net (10.6.2). The
// operands of a modport expression are neither.
interface Bus;
  wire [3:0] a, b;
  modport m(output .p({a, b}));
endinterface
module Use(Bus.m x);
  initial begin
    // CHECK: error: force cannot name a part of a variable or of a modport expression
    force x.p[5:2] = 4'hf;
  end
endmodule
module top;
  Bus i();
  Use u(i);
endmodule
