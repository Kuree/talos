// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.2s && %t.2s | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: talos -O0 --debug-check-wakeups %s -o %t.chk && %t.chk | FileCheck %s

// A procedural assign or force follows what it reads through a virtual
// interface, in whichever way it finds the interface, for every type of member
// (IEEE 1800-2023 4.9.2, 10.6, 25.5.4, 25.9). Changes in an instance that a
// known handle does not select cause no evaluation.
class C; int v; endclass
interface Sub; int x; function automatic int get(); return x; endfunction endinterface
interface I;
  typedef struct { int p; int w[3]; } S;
  typedef union packed { bit [69:0] c; logic [69:0] l; } U;
  int x, q[$], as[string]; S s; U u; C o = new; string str; Sub sub();
  logic [199:0] big; logic [129:0] drv; wire [129:0] net = drv;
  function automatic int get(); return x; endfunction
  function automatic int inner(); return sub.x; endfunction
  modport m(input x, o, .top_bits(big[190:180]), .pair({s.w[2][3:0], s.w[2][3:0]}));
endinterface
module top;
  typedef struct { int z; virtual I i; } R;
  I a(), b(); virtual I v[$]; virtual I.m p; R r[$]; int k, runs, seen, checks;
  function automatic int pick(); return k + 0; endfunction
  function automatic virtual I two(); if (k == 0) return v[0]; return v[1]; endfunction
  function automatic void give(output virtual I h); h = v[k]; endfunction
  function automatic virtual I out(); give(out); endfunction
  function automatic virtual I last(); virtual I t[$] = v; repeat (k) void'(t.pop_front()); return t[0]; endfunction
  function automatic int indexed(); virtual I h = v[pick()]; return h.x + h.big[190:180] + h.net[128:120] + h.u.c[69:60] + h.s.w[2] + h.str.len() + h.q[0] + h.as["k"] + h.o.v; endfunction
  function automatic int returned(); virtual I h = two(); return h.x + h.big[190:180] + h.net[128:120] + h.u.c[69:60] + h.s.w[2] + h.str.len() + h.q[0] + h.as["k"] + h.o.v; endfunction
  function automatic int given(); virtual I h = out(); return h.x + h.big[190:180] + h.net[128:120] + h.u.c[69:60] + h.s.w[2] + h.str.len() + h.q[0] + h.as["k"] + h.o.v; endfunction
  function automatic int popped(); virtual I h = last(); return h.x + h.big[190:180] + h.net[128:120] + h.u.c[69:60] + h.s.w[2] + h.str.len() + h.q[0] + h.as["k"] + h.o.v; endfunction
  function automatic int field(); virtual I h = r[pick()].i; return h.x + h.big[190:180] + h.net[128:120] + h.u.c[69:60] + h.s.w[2] + h.str.len() + h.q[0] + h.as["k"] + h.o.v; endfunction
  function automatic int port(); return p.x + p.o.v + p.top_bits + p.pair[7:4]; endfunction
  function automatic int called(); return v[pick()].get(); endfunction
  function automatic int nested(); return v[k].sub.x + v[pick()].sub.get() + v[k].inner(); endfunction
  function automatic int known(); virtual I h = v[k]; runs++; return h.x; endfunction
  int f0, g0, f1, g1, f2, g2, f3, g3, f4, g4, f5, g5, f6, g6, f7, g7, fk;
  // Every result has to be the present value of its function.
  task check(string what);
    #1 checks++;
    if (f0 != indexed() || g0 != indexed()) $display("indexed is late after a change of %s", what);
    if (f1 != returned() || g1 != returned()) $display("returned is late after a change of %s", what);
    if (f2 != given() || g2 != given()) $display("given is late after a change of %s", what);
    if (f3 != popped() || g3 != popped()) $display("popped is late after a change of %s", what);
    if (f4 != field() || g4 != field()) $display("field is late after a change of %s", what);
    if (f5 != port() || g5 != port()) $display("port is late after a change of %s", what);
    if (f6 != called() || g6 != called()) $display("called is late after a change of %s", what);
    if (f7 != nested() || g7 != nested()) $display("nested is late after a change of %s", what);
    if (fk != v[k].x) $display("known is late after a change of %s", what);
  endtask
  task set(virtual I i, int n);
    i.x = n; check("x");
    i.q[0] = n; check("q");
    i.as["k"] = n; check("as");
    i.s.w[2] = n; check("s");
    i.u.l[69:60] = n; check("u");
    i.o.v = n; check("o.v");
    i.str = {n{"z"}}; check("str");
    i.big[190:180] = n; check("big");
    i.drv[128:120] = n; check("net");
    i.sub.x = n; check("sub.x");
  endtask
  initial begin
    a.q = '{0}; b.q = '{0}; a.as["k"] = 0; b.as["k"] = 0; a.u = 0; b.u = 0; a.big = 0; b.big = 0; a.drv = 0; b.drv = 0;
    v = '{a, b}; r = '{'{0, a}, '{1, b}}; p = a; b.x = 100; b.o.v = 7; #1;
    force f0 = indexed(); assign g0 = indexed();
    force f1 = returned(); assign g1 = returned();
    force f2 = given(); assign g2 = given();
    force f3 = popped(); assign g3 = popped();
    force f4 = field(); assign g4 = field();
    force f5 = port(); assign g5 = port();
    force f6 = called(); assign g6 = called();
    force f7 = nested(); assign g7 = nested();
    force fk = known();
    set(a, 1);
    set(a, 2);
    seen = runs; set(b, 3); $display("%0d runs for another instance", runs - seen);
    k = 1; check("k"); p = b; check("p");
    set(b, 4);
    b.o = new; check("o"); b.q = '{9}; check("q"); v[1] = a; check("v[1]"); v[1] = b; check("v[1]");
    set(b, 5);
    $display("%0d checks, %0d %0d", checks, f0, g7);
    $finish(0);
  end
endmodule
// CHECK: {{^}}0 runs for another instance
// CHECK-NEXT: {{^}}56 checks, 45 15
