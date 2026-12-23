// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// A modport expression may select an element or a slice of a packed array, or
// an indexed part-select, and names those bits (IEEE 1800-2023 7.4.6, 11.5.1,
// 25.5.4).
typedef struct packed { logic [3:0] hi; logic [7:0] f; logic [3:0] lo; } S;
interface I;
  logic [15:0] v = 16'h1234;
  logic [0:15] up = 16'h1234;
  logic [3:0][7:0] p = 32'h11223344;
  logic [0:3][7:0] q = 32'h11223344;
  S [1:0] s = 32'h12345678;
  modport m(input .a(v[8+:4]), input .b(v[11-:4]), input .c(up[4+:4]),
            input .d(p[1]), input .e(p[2:1]), input .f(p[1][7:4]),
            input .g(q[1:2]), input .h(q[2-:2]), input .i(s[0].f),
            input .j(s[1].f[3:0]), input .k(v[14+:4]));
endinterface
interface W;
  logic [15:0] v = 16'h1234;
  logic [3:0][7:0] p = 32'h11223344;
  modport m(output .a(v[8+:4]), output .b(p[1]), output .c(p[3:2]));
endinterface
module reader(I.m i);
  initial #1 $display("%h %h %h %h %h %h %h %h %h %h %b", i.a, i.b, i.c, i.d,
                      i.e, i.f, i.g, i.h, i.i, i.j, i.k);
endmodule
module writer(W.m w);
  initial begin
    #1 w.a = 4'hf;
    w.b = 8'haa;
    w.c = 16'hbbcc;
  end
endmodule
module top;
  I i();
  W w();
  reader r(i.m);
  writer s(w.m);
  initial #2 $display("%h %h", w.v, w.p);
endmodule

// CHECK: 2 2 2 33 2233 3 2233 2233 67 3 xx00
// CHECK-NEXT: 1f34 bbccaa44
