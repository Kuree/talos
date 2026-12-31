// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// A constraint may call a function that has no side effects and keeps no state
// (IEEE 1800-2023 18.5.11), also through a virtual interface, which runs the
// function of the instance it selects then (25.9). A random argument is solved
// before the call, so that randomize() may fail.

// CHECK: 1 6 4 8
// CHECK-NEXT: 1 28 40 16
// CHECK-NEXT: 1 35
// CHECK-NEXT: 1 7
// CHECK-NEXT: 1 21
// CHECK-NEXT: null 0
// CHECK-NEXT: range 0 fail 1 pass 1
// An always_comb waits for what the function of each instance reads.
// CHECK-NEXT: wake 20
// CHECK-NEXT: wake 20
// CHECK-NEXT: other element 0

interface ifc;
  int m = 3, t[4];
  function int scale(int x);
    return m * x;
  endfunction
  function int sum(int x);
    sum = 0;
    for (int i = 0; i < x; i++) sum += (i & 1) ? t[1] : t[0];
  endfunction
  function automatic bit fits(int x);
    if (x > m) return 0;
    return 1;
  endfunction
  function automatic int outer(int x);
    return inner(x) + 1;
  endfunction
  function automatic int inner(int x);
    int y;
    y = x;
    repeat (2) y += m;
    return y;
  endfunction
  function automatic int second();
    return t[1];
  endfunction
  modport mp (import scale);
endinterface

module top;
  ifc i0 (), i1 ();
  class A;
    rand int k, j, z;
    virtual ifc b;
    int by = 2;
    constraint c { k == b.scale(by); j == b.sum(3); z == b.outer(1); }
  endclass
  class C;
    virtual ifc.mp p;
    rand int z;
    constraint c { z == p.scale(5); }
  endclass
  class D;
    virtual ifc b;
    rand bit [3:0] n;
    constraint c { n inside {[2:9]}; b.fits(n); }
  endclass
  A a = new;
  C c = new;
  D d = new;
  virtual ifc w, u = i1;
  class E;
    rand int k;
  endclass
  E e = new;
  int y, runs, start;
  always_comb begin
    void'(e.randomize() with { k == u.second(); });
    y = e.k;
    runs++;
  end
  int z, ok, bad, passes, fails;
  initial begin
    i0.t = '{1, 2, 3, 4};
    i1.t = '{10, 20, 30, 40};
    i1.m = 7;
    a.b = i0;
    ok = a.randomize();
    $display("%0d %0d %0d %0d", ok, a.k, a.j, a.z);
    a.b = i1;
    a.by = 4;
    ok = a.randomize();
    $display("%0d %0d %0d %0d", ok, a.k, a.j, a.z);
    c.p = i1;
    ok = c.randomize();
    $display("%0d %0d", ok, c.z);
    w = i1;
    ok = std::randomize(z) with { z == w.scale(1); };
    $display("%0d %0d", ok, z);
    ok = std::randomize(z) with { z == w.scale(3); };
    $display("%0d %0d", ok, z);
    ok = d.randomize();
    $display("null %0d", ok);
    d.b = i0;
    repeat (200)
      if (d.randomize()) begin
        passes++;
        if (d.n < 2 || d.n > 3) bad++;
      end else fails++;
    $display("range %0d fail %0d pass %0d", bad, fails > 0, passes > 0);
    #1 i1.t[1] = 6;
    #1 $display("wake %0d", y);
    i1.t[1] = 7;
    #1 $display("wake %0d", y);
    start = runs;
    i1.t[2] = 8;
    #1 $display("other element %0d", runs - start);
    $finish(0);
  end
endmodule
