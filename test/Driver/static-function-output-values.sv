// RUN: talos -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s --check-prefix=CHECK --check-prefix=FOUR
// RUN: talos -O0 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s --check-prefix=CHECK --check-prefix=FOUR
// RUN: talos -O3 --two-state %s -o %t.2s
// RUN: %t.2s | FileCheck %s --check-prefix=CHECK --check-prefix=TWO

// IEEE 1800-2023 6.21, 13.4.2: the arguments of a static function are static
// variables, so an output that a call does not write has the value from the
// call before, or its default before the first one. Each instance has its own
// variables (13.3.2), and a package has one of each.

package p;
  function void keep(bit s, output int y); if (s) y = 21; endfunction
endpackage

interface ifc;
  function void keep(bit s, output int y); if (s) y = 23; endfunction
endinterface

module sub #(int V = 0);
  int own, shared;
  function void keep(bit s, output int y); if (s) y = V; endfunction
  function void both(bit s); keep(s, own); p::keep(s, shared); endfunction
endmodule

module top;
  typedef struct { int a; logic [7:0] b; string s; } rec_t;
  class C;
    int v = 7;
    function void m(bit s, output int y); if (s) y = 5; endfunction
  endclass

  function void f(bit s, output int y); if (s) y = 9; endfunction
  function void four(bit s, output logic [3:0] y); if (s) y = 9; endfunction
  function void open(int s, output int y);
    case (s) 1: y = 1; 2: y = 2; endcase
  endfunction
  function void loop(int n, output int y);
    for (int i = 0; i < n; i++) y = i + 1;
  endfunction
  function void leave(int n, output int y);
    if (n == 0) return;
    y = n;
  endfunction
  function void quit(int n, output int y);
    begin : b if (n == 0) disable b; y = n; end
  endfunction
  function void add(int n, output int y); y = y + n; endfunction
  function void members(bit s, output rec_t y);
    y.a = 1;
    if (s) begin y.b = 8'h12; y.s = "hey"; end
  endfunction
  function void element(int i, output int y[4]); y[i] = i + 1; endfunction
  function void queue(int i, output int y[$]); y.push_back(i); endfunction
  function void handle(bit s, output C y); if (s) y = new; endfunction
  function void other(bit s = 0, output int y, input int k = 3);
    if (s) y = k;
  endfunction
  function automatic void auto(bit s, output int y); if (s) y = 9; endfunction
  function int result(bit s); if (s) result = 6; endfunction
  function int skipped(bit s, output int y);
    if (s && result(1) == 6) y = 48;
    return 0;
  endfunction
  function void nested(int n, output int y);
    int d;
    if (n > 0) nested(n - 1, d);
    if (n == 0) y = 50;
  endfunction
  // Some iterations of these loops, or none, write their bit.
  function void stop(int n, output bit [7:0] y);
    for (int i = 0; i < 8; i++) begin if (i == n) break; y[i] = 1; end
  endfunction
  function automatic void advance(ref int i, input int n); i += n; endfunction
  function void jump(int n, output bit [7:0] y);
    for (int i = 0; i < 8; i++) begin y[i] = 1; advance(i, n); end
  endfunction
  function void once(int n, output bit [7:0] y);
    begin static int i = 0; for (; i < 8; i++) y[i] = n; end
  endfunction
  function void every(bit [7:0] n, output bit [7:0] y);
    for (int i = 7; i >= 0; i--) y[i] = ~n[i];
  endfunction
  function automatic int value(bit s); int y; f(s, y); return y; endfunction

  bit [7:0] v;
  sub #(1) s1();
  sub #(2) s2();
  ifc i1();
  ifc i2();
  virtual ifc vi;
  int a, b, x[4], qq[$];
  logic [3:0] l;
  rec_t r;
  C h, o;

  initial begin
    // CHECK: first 0
    f(0, a); $display("first %0d", a);
    // FOUR: unknown xxxx
    // TWO: unknown 0000
    four(0, l); $display("unknown %b", l);
    // CHECK: f 9 1001
    f(1, a); f(0, b); four(1, l); l = 0; four(0, l); $display("f %0d %b", b, l);
    // CHECK: case 2
    open(2, a); open(3, b); $display("case %0d", b);
    // CHECK: loop 3
    loop(3, a); loop(0, b); $display("loop %0d", b);
    // CHECK: return 4
    leave(4, a); leave(0, b); $display("return %0d", b);
    // CHECK: disable 5
    quit(5, a); quit(0, b); $display("disable %0d", b);
    // CHECK: read 7
    add(3, a); add(4, b); $display("read %0d", b);
    // CHECK: members 1 12 hey
    members(1, r); r.b = 0; r.s = ""; members(0, r);
    $display("members %0d %h %s", r.a, r.b, r.s);
    // CHECK: element 0 2 0 4
    element(1, x); element(3, x);
    $display("element %0d %0d %0d %0d", x[0], x[1], x[2], x[3]);
    // CHECK: queue 2
    queue(1, qq); queue(2, qq); $display("queue %0d", qq.size());
    // CHECK: handle 7
    handle(1, h); h = null; handle(0, h); $display("handle %0d", h.v);
    // CHECK: default 3
    other(1, a); other(, b); $display("default %0d", b);
    // CHECK: automatic 0
    auto(1, a); auto(0, b); $display("automatic %0d", b);
    // CHECK: result 6
    a = result(1); b = result(0); $display("result %0d", b);
    // CHECK: skipped 48
    void'(skipped(1, a)); void'(skipped(0, b)); $display("skipped %0d", b);
    // CHECK: nested 50
    nested(2, a); $display("nested %0d", a);
    // CHECK: method 0
    o = new; o.m(1, a); o.m(0, b); $display("method %0d", b);
    // CHECK: instances 1 0 21
    s1.both(1); s2.both(0);
    $display("instances %0d %0d %0d", s1.own, s2.own, s2.shared);
    // CHECK: interfaces 0 23
    vi = i1; vi.keep(1, a);
    vi = i2; vi.keep(0, a);
    vi = i1; vi.keep(0, b);
    $display("interfaces %0d %0d", a, b);
    // CHECK: loops ff ff ff 3e
    stop(8, v); stop(2, v); $write("loops %h", v);
    jump(0, v); jump(1, v); $write(" %h", v);
    once(1, v); once(0, v); $write(" %h", v);
    every(8'h35, v); every(8'hc1, v); $display(" %h", v);
    // The call in $strobe leaves the variable as it is (4.4.2.9).
    // CHECK: strobe 9
    $strobe("strobe %0d", value(1));
    a = 0; loop(0, a);
    // CHECK: after 3
    #1 $display("after %0d", a);
  end
endmodule
