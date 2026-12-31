// RUN: talos -emit-talos %s | talos-opt --talos-sim-prepare --test-talos-inferred-waits -o /dev/null | FileCheck %s

class Base; int x; endclass
class C extends Base;
  int x;
  C link;
  function int f(int k); return x+k; endfunction
  // CHECK: @* {Base::x, C::link, C::x}
  task t; @* $display(x+this.x+super.x+this.link.x); endtask
endclass
module top;
  C p,a,b,h[2],q[$];
  struct { C c; int tag; } r;
  int d,i,z;
  // CHECK-NEXT: @* {top.p}
  // CHECK-NEXT: always_comb {}
  always @* $display(p.x);
  always_comb $display(p.x);
  // CHECK-NEXT: @* {top.p}
  // CHECK-NEXT: always_comb {top.p}
  always @* $display(p!=null);
  always_comb $display(p!=null);
  // CHECK-NEXT: @* {top.p}
  // CHECK-NEXT: always_comb {top.p}
  // CHECK-NEXT: always_latch {top.p}
  always @* $display(p==null ? -1 : p.x);
  always_comb $display(p==null ? -1 : p.x);
  always_latch if (p!=null) $display(p.x);
  // CHECK-NEXT: @* {top.d, top.p}
  // CHECK-NEXT: always_comb {top.d}
  always @* $display(p.f(d));
  always_comb $display(p.f(d));
  // CHECK-NEXT: @* {top.d, top.h, top.i}
  // CHECK-NEXT: always_comb {top.d, top.i}
  always @* $display(h[i].f(d));
  always_comb $display(h[i].f(d));
  // CHECK-NEXT: @* {top.d, top.h, top.i}
  // CHECK-NEXT: @* {top.q, top.r}
  initial @* begin i=1; $display(h[i].x+d); i=0; end
  always @* $display(r.c.x+q[0].x);
  function automatic C pick; return i?a:b; endfunction
  // CHECK-NEXT: @* {}
  // CHECK-NEXT: always_comb {top.a, top.b, top.i}
  initial @* $display(pick().x);
  always_comb $display(pick().x);

  mailbox #(int) mb;
  chandle ptr;
  // CHECK-NEXT: @* {top.mb}
  // CHECK-NEXT: always_comb {}
  always @* $display(mb.num());
  always_comb $display(mb.num());
  // CHECK-NEXT: @* {top.d, top.mb, top.q}
  // CHECK-NEXT: always_comb {top.q}
  always @* $display($bits(d)+q.size()+mb.num()+(ptr!=null));
  always_comb $display($bits(d)+q.size()+mb.num()+(ptr!=null));
  // CHECK-NEXT: @* {top.d, top.p}
  // CHECK-NEXT: always_comb {top.d}
  always @* assert(d) else $display(p.x);
  always_comb assert(d) else $display(p.x);

  class R; rand int x; constraint c {x>=i;} endclass
  R obj;
  // CHECK-NEXT: @* {top.d, top.obj}
  // CHECK-NEXT: always_comb {top.d}
  initial @* void'(obj.randomize() with {x==local::d;});
  always_comb z=obj.randomize() with {x==local::d;};
endmodule
