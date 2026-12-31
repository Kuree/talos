// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// A constant select of an unpacked pattern waits only for the operand that it
// names (9.2.2.2.1, 9.4.2.2, 11.5.3).
typedef struct { real r; string s; bit [3:0] b; } Mix;
typedef logic [3:0] Row[0:2];
interface Bus;
  string s;
  real r;
  logic [3:0] a = 0, b = 0, c = 0;
  modport m(input .q(Mix'{r, s, b}), .v(Row'{a, b, c}));
endinterface
module Use(Bus.m x);
  function automatic logic [1:0] middle(); return x.v[1][2:1]; endfunction
  always_comb if ($time) $display("s %0t %s", $time, x.q.s);
  always_comb if ($time) $display("b %0t %b", $time, middle());
  always @* if ($time) $display("r %0t %.1f", $time, x.q.r);
endmodule
module top;
  Bus i();
  Use u(i);
  initial begin
    #1 i.s = "one";
    #1 i.r = 1.5;
    #1 i.a = 7;
    #1 i.b = 1;
    #1 i.b = 7;
    #1 i.c = 7;
    #1 $display("end");
  end
endmodule

// CHECK: s 1 one
// CHECK-NEXT: r 2 1.5
// CHECK-NEXT: b 5 11
// CHECK-NEXT: end
