// RUN: talos -emit-talos %s | talos-opt --talos-sim-prepare --test-talos-inferred-waits -o /dev/null | FileCheck %s

package P;
  int s, g;
  function automatic int f(int a=s, int b=0); return a+b+g; endfunction
endpackage
class K;
  static int g;
endclass
module top;
  typedef struct { int m[string]; } record;
  record r;
  wire [7:0] w;
  int a,b,n,o,d,x,o1,x1;
  function automatic int F(const ref record p);
    static int t;
    return w[5] + t + K::g + p.m["b"][3:1];
  endfunction
  // CHECK: @* {top.r}
  // CHECK-NEXT: always_comb {K::g, top.r["b"]<1+3>, top.w<5+1>}
  always @* $display(F(r));
  always_comb $display(F(r));

  function automatic int R(const ref int u,v, input int depth);
    return depth ? R(v,u,depth-1) : u[0];
  endfunction
  // CHECK-NEXT: @* {top.a, top.b, top.n}
  // CHECK-NEXT: always_comb {top.a<0+1>, top.b<0+1>, top.n}
  always @* $display(R(a,b,n));
  always_comb $display(R(a,b,n));

  typedef struct {int x,y;} pair_t;
  pair_t A[2];
  int i;
  function automatic int get(const ref pair_t p); return p.x; endfunction
  // CHECK-NEXT: @* {top.A, top.i}
  // CHECK-NEXT: always_comb {top.A, top.i}
  always @* $display(get(A[i]));
  always_comb $display(get(A[i]));

  function automatic void fill(output int arg, input int data);
    arg = arg + data;
  endfunction
  // CHECK-NEXT: @* {top.d, top.o1}
  // CHECK-NEXT: always_comb {top.d}
  initial @* begin $display(o1); fill(o1,d); end
  always_comb begin $display(o); fill(o,d); end

  int g;
  function automatic void put(ref int u,v); v = u + g; endfunction
  // CHECK-NEXT: @* {top.x1}
  // CHECK-NEXT: always_comb {top.g}
  initial @* put(x1,x1);
  always_comb put(x,x);

  // CHECK-NEXT: @* {P::s, top.d}
  // CHECK-NEXT: always_comb {P::g, P::s, top.d}
  always @* $display(P::f(.b(d)));
  always_comb $display(P::f(.b(d)));
  // CHECK-NEXT: @* {top.d}
  // CHECK-NEXT: always_comb {P::g, top.d}
  always @* $display(P::f(d));
  always_comb $display(P::f(d));
endmodule
