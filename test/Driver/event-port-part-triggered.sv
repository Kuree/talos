// RUN: rm -rf %t && mkdir -p %t
// RUN: talos -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// An event port or a modport expression can name a part of a variable: an
// element or a row of an array, or a member of a structure (IEEE 1800-2023
// 23.3.3.2, 25.5.4). A block that reads the state of the event, and an event
// control, follow that part and not another event of the variable (9.2.2.2.1,
// 9.4.2, 15.5.3).
typedef struct { event a; event b; event r[2]; } record;

module one(ref event x, input int n, output int o);
  always_comb o = x.triggered ? n + 100 : n;
endmodule

module row(ref event x[2], input int n, output int o);
  always_comb o = x[1].triggered ? n + 100 : n;
  always @(x[1]) $display("%m");
endmodule

module in(input event x[2], input int n, output int o);
  always_comb o = x[1].triggered ? n + 100 : n;
endmodule

interface bus;
  record s;
  modport m(ref .x(s.r));
endinterface

module view(bus.m p, input int n, output int o);
  always_comb o = p.x[1].triggered ? n + 100 : n;
endmodule

module top;
  int n, o[6];
  event e[2:1], f[2][2], g;
  record s;
  bus i();
  one element(e[1], n, o[0]);
  one member(s.b, n, o[1]);
  row nested(f[1], n, o[2]);
  row array(s.r, n, o[3]);
  in port(s.r, n, o[4]);
  view modports(i, n, o[5]);
  task show;
    #1 $display("%p", o);
    n++;
  endtask
  initial begin
    // CHECK: '{0, 0, 0, 0, 0, 0}
    show;
    // CHECK-NEXT: '{101, 1, 1, 1, 1, 1}
    ->e[1]; show;
    // CHECK-NEXT: '{2, 2, 2, 2, 2, 2}
    ->e[2]; show;
    // CHECK-NEXT: '{3, 103, 3, 3, 3, 3}
    ->s.b; show;
    // CHECK-NEXT: top.nested
    // CHECK-NEXT: '{4, 4, 104, 4, 4, 4}
    ->f[1][1]; show;
    // CHECK-NEXT: '{5, 5, 5, 5, 5, 5}
    ->f[0][1]; show;
    // CHECK-NEXT: top.array
    // CHECK-NEXT: '{6, 6, 6, 106, 106, 6}
    ->s.r[1]; show;
    // CHECK-NEXT: '{7, 7, 7, 7, 7, 107}
    ->i.s.r[1]; show;
    // The port now refers to the event g.
    // CHECK-NEXT: '{8, 108, 8, 8, 8, 8}
    s.b = g; ->g; show;
    $finish(0);
  end
endmodule
