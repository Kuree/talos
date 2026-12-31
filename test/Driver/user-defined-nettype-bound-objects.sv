// RUN: talos -O3 -DLAST=b %s -o %t && %t | FileCheck %s
// RUN: not talos -O3 -DLAST=g %s -o %t.err 2>&1 | FileCheck %s --check-prefix=ERROR

// A resolver may change the objects that it creates (6.6.7), whatever way a
// handle takes from one variable to another: by ref, output or inout (13.5),
// as a result (13.4.1), through $cast (8.16) or a constructor (8.7). The same
// functions pass on an external object, which the resolver must not change.
class Box;
  int x = 2;
  function new(int v = 2);
    x = v;
  endfunction
  function Box me();
    return this;
  endfunction
endclass
class Derived extends Box;
  function new();
    super.new(3);
    x = 4;
  endfunction
endclass
class Binder;
  function new(ref Box p, input Box q);
    p = q;
  endfunction
endclass
class DerivedBinder extends Binder;
  function new(ref Box p, input Box q);
    super.new(p, q);
  endfunction
  virtual function void bind_it(ref Box p, input Box q);
  endfunction
endclass
class OtherBinder extends DerivedBinder;
  function new(ref Box p, input Box q);
    super.new(p, q);
  endfunction
  virtual function void bind_it(ref Box p, input Box q);
    p = q;
  endfunction
endclass

module top;
  Box g = new;
  function automatic void bind_ref(ref Box p, input Box q);
    p = q;
  endfunction
  function automatic void bind_twice(ref Box p, input Box q);
    Box t;
    bind_ref(t, q);
    bind_ref(p, t);
  endfunction
  function automatic void bind_out(output Box p, input Box q);
    p = q;
  endfunction
  function automatic void swap(inout Box p, inout Box q);
    Box t = p;
    p = q;
    q = t;
  endfunction
  function automatic void bind_cast(ref Box p, input Box q);
    if (!$cast(p, q)) p = null;
  endfunction
  // The write goes through one reference, the assignment through another.
  function automatic void bind_alias(ref Box p, const ref Box same,
                                     input Box q);
    p = q;
    same.x = 1;
  endfunction
  // The formals change places with each call.
  function automatic void bind_later(ref Box p, input Box q, r, int n);
    if (n) bind_later(p, r, q, n - 1);
    else p = q;
  endfunction
  function automatic Box pick(Box p, q);
    if (p.x > 100) return p;
    pick = q;
  endfunction

`define RESOLVER(NAME, BODY) \
  function automatic int f_``NAME(input int drivers[]); \
    Box a = new, b = new; \
    BODY \
    a.x = drivers[0] + g.x; \
    return a.x; \
  endfunction \
  nettype int t_``NAME with f_``NAME; \
  t_``NAME NAME; \
  assign NAME = 7;

  // ERROR-COUNT-13: error: net resolution function 'top.f_{{.*}}' changes an external object
  // ERROR-NOT: error:
  `RESOLVER(n0, bind_ref(a, `LAST);)
  `RESOLVER(n1, bind_twice(a, `LAST);)
  `RESOLVER(n2, bind_out(a, `LAST);)
  `RESOLVER(n3, Box c = `LAST; swap(b, c); swap(a, b);)
  `RESOLVER(n4, bind_cast(a, `LAST);)
  `RESOLVER(n5, Box c = a; bind_alias(a, a, `LAST);)
  `RESOLVER(n6, bind_later(a, b, `LAST, 1);)
  `RESOLVER(n7, a = pick(b, `LAST);)
  `RESOLVER(n8, a = `LAST.me();)
  `RESOLVER(n9, DerivedBinder c = new(a, `LAST);)
  `RESOLVER(n10, OtherBinder o = new(b, b); DerivedBinder c = o;
                 c.bind_it(a, `LAST);)
  `RESOLVER(n11, bind_ref(a, drivers[0] > 3 ? `LAST : b);)
  `RESOLVER(n12, Box c = b; repeat (3) begin bind_ref(a, c);
                 bind_ref(c, `LAST); end)
  // A derived object changes itself while it is built.
  `RESOLVER(n13, Derived c = new; a = c;)
  initial
    #1 $display("%0d %0d %0d %0d %0d %0d %0d %0d %0d %0d %0d %0d %0d %0d, %0d",
                n0, n1, n2, n3, n4, n5, n6, n7, n8, n9, n10, n11, n12, n13,
                g.x);
  // CHECK: 9 9 9 9 9 9 9 9 9 9 9 9 9 9, 2
endmodule
