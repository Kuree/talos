// The strength of a scalar net (IEEE 1800-2023 21.2.1.4) that a select names
// in an interface, a modport or a virtual interface, also with a variable
// index.
// RUN: talos -O3 %s -o %t.exe
// RUN: %t.exe | FileCheck %s

interface bus;
  wire [3:0] v;
  wire [2:0] u[2];
  wire [0:3] q;
  assign (weak0, weak1) v = 4'b0101;
  assign (weak0, weak1) u[1] = 3'b110;
  assign (pull0, pull1) q = 4'b0110;
  modport mp(input v, .x(v));
endinterface

module child(bus.mp m);
  initial #2 $display("modport %v %v %v", m.v[2], m.v[1], m.x[0]);
endmodule

module top;
  bus i();
  child c(i);
  virtual bus vi = i;
  wire [3:0] p;
  assign (weak0, weak1) p = 4'b0101;
  integer k;
  initial begin
    #1;
    $display("select %v %v %v", i.v[2], i.v[1], i.u[1][0]);
    $display("virtual %v %v %v", vi.v[2], vi.v[1], vi.u[1][0]);
    for (k = 1; k < 5; k++)
      $display("index %0d %v %v %v %v %v", k, p[k], i.v[k], vi.v[k], i.q[k],
               i.u[k][1]);
    k = 'x;
    $display("unknown %v %v", p[k], i.v[k]);
  end
endmodule

// CHECK: select We1 We0 We0
// CHECK-NEXT: virtual We1 We0 We0
// CHECK-NEXT: index 1 We0 We0 We0 Pu1 We1
// CHECK-NEXT: index 2 We1 We1 We1 Pu1 StX
// CHECK-NEXT: index 3 We0 We0 We0 Pu0 StX
// CHECK-NEXT: index 4 StX StX StX StX StX
// CHECK-NEXT: unknown StX StX
// CHECK-NEXT: modport We1 We0 We1
