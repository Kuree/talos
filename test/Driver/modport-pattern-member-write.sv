// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --vpi=read %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t && %t | FileCheck %s

// IEEE 1800-2023 7.4.5, 10.9, 25.5.4: a modport expression can be an
// assignment pattern. A write to a member, an element or a part of one writes
// only the operand that it names, through a port and a virtual interface. Each
// write is also made to a variable of the same type, and the two must agree.
// CHECK: wrong=0
// CHECK-NEXT: wrong=0
// CHECK-NEXT: calls=1,1,2
// CHECK-NEXT: comb=2:1,4:3,
// CHECK-NEXT: star=2:1,4:3,
// CHECK-NEXT: elem=6:5,7:4,7:6,
// CHECK-NEXT: net=9 6
// CHECK-NEXT: list=9 8 object=3 scan=2

package P;
  typedef struct packed { logic [3:0] a; bit [0:3] b; } S;
  typedef struct packed { S s; logic signed [7:0] n; } N;
  typedef logic [7:0] Q[0:2];
  typedef logic [1:0][0:7] W;
  typedef struct { S s; int k; logic [7:0] m[2]; string t; } U;
  typedef U V[2:1];
  typedef S M[2];
endpackage

interface I;
  import P::*;
  logic [3:0] a, b, c, d, n0, n1;
  logic [7:0] e, q0, q2, mem[2], raw, w1;
  logic [0:7] w0;
  U u0, u1;
  modport o(output .p(S'{a, b}), output .n(N'{S'{c, d}, e}),
            output .q(Q'{q0, mem[1], q2}), output .w(W'{w0, w1}),
            output .u(V'{u0, u1}), output .z(M'{raw, S'{n0, n1}}));
endinterface

`define BOTH(TARGET, VALUE) \
  x.TARGET = VALUE; \
  h.TARGET = VALUE; \
  check(`__LINE__); \
  x.TARGET <= ~(VALUE); \
  h.TARGET <= ~(VALUE); \
  #1 check(`__LINE__); \
  x.TARGET += VALUE; \
  h.TARGET += VALUE; \
  x.TARGET++; \
  h.TARGET++; \
  check(`__LINE__);

`define WRITES \
  import P::*; \
  struct { S p; N n; Q q; W w; V u; M z; } h; \
  int wrong = 0, i, j; \
  logic [1:0] unknown = 'x; \
  function automatic void check(int line); \
    if (x.p !== h.p || x.n !== h.n || x.q !== h.q || x.w !== h.w || \
        x.z !== h.z || x.u[1].s !== h.u[1].s || x.u[2].s !== h.u[2].s || \
        x.u[1].k !== h.u[1].k || x.u[2].k !== h.u[2].k || \
        x.u[1].m !== h.u[1].m || x.u[2].m !== h.u[2].m || \
        x.u[1].t != h.u[1].t || x.u[2].t != h.u[2].t) begin \
      wrong++; \
      $display("line %0d i=%0d j=%0d", line, i, j); \
    end \
  endfunction \
  initial begin \
    x.p = 0; \
    h.p = 0; \
    x.n = 0; \
    h.n = 0; \
    x.z = '{default: 0}; \
    h.z = '{default: 0}; \
    #1; \
    `BOTH(p.a, 4'h6) \
    `BOTH(p.b, 4'h9) \
    `BOTH(p.b[1], 1'b1) \
    `BOTH(p.a[2:1], 2'b01) \
    `BOTH(n.s.a, 4'h3) \
    `BOTH(n.s.b[2:3], 2'b10) \
    `BOTH(n.n, -8'sd5) \
    x.n.n >>>= 1; \
    h.n.n >>>= 1; \
    check(`__LINE__); \
    `BOTH(q[1], 8'h3c) \
    `BOTH(w[1][0:2], 3'h5) \
    `BOTH(z[0].b, 4'hc) \
    `BOTH(u[2].s.a, 4'h2) \
    x.u[1].t = "one"; \
    h.u[1].t = "one"; \
    x.q[1:2] = '{8'h12, 8'h34}; \
    h.q[1:2] = '{8'h12, 8'h34}; \
    check(`__LINE__); \
    for (i = -1; i < 4; i++) begin \
      `BOTH(q[i], 8'h5a) \
      `BOTH(q[i][3:2], 2'b10) \
      `BOTH(w[i], 8'h1e) \
      `BOTH(z[i].a, 4'h7) \
      `BOTH(u[i].k, 32'd77) \
      x.u[i].t = "two"; \
      h.u[i].t = "two"; \
      x.q[i +: 2] = '{8'h56, 8'h78}; \
      h.q[i +: 2] = '{8'h56, 8'h78}; \
      check(`__LINE__); \
      // The other member of the element keeps its later value (10.4.2). \
      x.z[i].a <= 4'h1; \
      h.z[i].a <= 4'h1; \
      x.z[i].b = 4'h2; \
      h.z[i].b = 4'h2; \
      #1 check(`__LINE__); \
      for (j = -1; j < 5; j++) begin \
        `BOTH(p.b[j], 1'b1) \
        `BOTH(z[i].b[j], 1'b1) \
        `BOTH(u[i].m[j][2], 1'b1) \
        `BOTH(q[i][j +: 2], 2'b01) \
      end \
    end \
    `BOTH(q[unknown], 8'h99) \
    `BOTH(z[unknown].a, 4'h9) \
    $display("wrong=%0d", wrong); \
  end

module port_writer(I.o x);
  `WRITES
endmodule

module virtual_writer(I target);
  virtual I.o x = target;
  `WRITES
endmodule

class Object;
  int value;
endclass

interface J;
  typedef struct packed { logic [3:0] a; logic [3:0] b; } S;
  typedef logic [3:0] T[2];
  logic [3:0] a, c, d;
  bit [3:0] b;
  wire [3:0] m, n;
  typedef struct { int list[$]; Object object; } H;
  typedef H G[2];
  H h0, h1;
  modport o(output .p(S'{a, b}), output .q(T'{c, d}),
            output .h(G'{h0, h1}));
  modport i(input .p(S'{a, b}), input .q(T'{c, d}));
  modport w(output .r(S'{m, n}));
endinterface

module reader(J.i x);
  string comb = "", star = "", elem = "";
  always_comb if ($time) comb = {comb, $sformatf("%0d:%0d,", $time, x.p.a)};
  always @* if ($time) star = {star, $sformatf("%0d:%0d,", $time, x.p.a)};
  always_comb if ($time) elem = {elem, $sformatf("%0d:%0d,", $time, x.q[1])};
endmodule

module net_writer(J.w x);
  assign x.r.a = 4'd9;
  assign x.r.b = 4'd6;
endmodule

module top;
  I pi();
  I vi();
  port_writer port_test(pi);
  virtual_writer virtual_test(vi);

  J j(), k();
  reader r(j);
  net_writer w(k);
  virtual J.o v[2];
  int calls, first, second, third;
  function automatic int f(int x);
    calls++;
    return x;
  endfunction
  initial begin
    v[0] = k;
    v[1] = j;
    #2 v[f(1)].p.a = 1;
    first = calls;
    calls = 0;
    #2 v[1].p.a <= 3;
    #2 v[1].q[f(1)] = 5;
    second = calls;
    calls = 0;
    #1 v[1].q[f(1)][f(1)] <= 1;
    v[1].q[1][0] = 0;
    third = calls;
    #5000 $display("calls=%0d,%0d,%0d", first, second, third);
    $display("comb=%s", r.comb);
    $display("star=%s", r.star);
    $display("elem=%s", r.elem);
    $display("net=%0d %0d", k.m, k.n);
    // Methods and members of objects start at the operand too.
    v[0].h[1].list.push_back(7);
    v[0].h[first].list.push_back(8);
    v[0].h[first].list[0] += 2;
    v[0].h[first].object = new;
    v[0].h[first].object.value = 3;
    void'($sscanf("2", "%h", v[0].p.a));
    $display("list=%0d %0d object=%0d scan=%0d", k.h1.list[0], k.h1.list[1],
             k.h1.object.value, k.a);
  end
endmodule
