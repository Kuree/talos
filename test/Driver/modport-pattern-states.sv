// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// An element of a pattern keeps its own type: x and z become 0 in a two-state
// member when it is read or written, and nowhere else (7.2.1, 10.9).
typedef struct packed { logic [3:0] a; bit [3:0] b; } Pair;
interface Bus;
  logic [7:0] v = 8'b0011_1100;
  logic [3:0] w = 'x;
  modport m(input .r(Pair'{v[5:2], w}), output .p(Pair'{v[5:2], w}),
            inout .q(Pair'{v[5:2], w}));
endinterface
module Use(Bus.m x);
  int k = 1;
  task automatic put(output logic [3:0] y); y = 4'b1x0z; endtask
  task automatic inc(inout logic [1:0] y); y++; endtask
  task show; $display("%b %b", top.i.v, top.i.w); endtask
  initial begin
    #1 $display("%b %b", x.r.b, x.r[5:2]);
    put(x.p.a); show;
    put(x.p.b); show;
    inc(x.q.b[2:1]); show;
    x.p.b[k+:2] = 2'b1x; show;
    x.p[4:1] <= 4'b1x1x;
    #1 show;
  end
endmodule
module top;
  Bus i();
  Use u(i);
endmodule

// CHECK: 0000 1100
// CHECK-NEXT: 001x0z00 xxxx
// CHECK-NEXT: 001x0z00 1000
// CHECK-NEXT: 001x0z00 1010
// CHECK-NEXT: 001x0z00 1100
// CHECK-NEXT: 001x0100 0100
