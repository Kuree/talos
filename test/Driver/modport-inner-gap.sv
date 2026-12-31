// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// The two missing bits of b consume the low bits of the RHS (11.5.1).
interface Bus;
  wire [3:0] a, b;
  modport out(output .p({a, b[5:2]}));
endinterface
module Drive(Bus.out x, input bit [7:0] d);
  assign x.p[7:6] = d[7:6];
  assign x.p[5:2] = {d[5:4], 2'b11};
endmodule
module top;
  Bus i();
  bit [7:0] d = 8'h6d;
  Drive drive(i, d);
  assign i.b = d[3:0];
  initial begin
    #2 $display("%h", {i.a, i.b});
    d = ~d;
    #2 $display("%h", {i.a, i.b});
  end
endmodule

// CHECK: 6d
// CHECK-NEXT: 92
