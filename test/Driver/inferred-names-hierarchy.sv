// RUN: talos -emit-talos %s | talos-opt --talos-sim-prepare --test-talos-inferred-waits -o /dev/null | FileCheck %s

package P; int g; endpackage
class H; int x; endclass
interface I;
  int s,x;
  H p;
  bit clk;
  logic [7:0] w;
  function automatic int f; return s+P::g; endfunction
  clocking cb @(posedge clk); input s; endclocking
  modport rd(input s, .Q({w[7:6],w[1:0]}));
endinterface
module M(I.rd p);
  always_comb $display(p.s);
  always @* $display(p.Q[2:1]);
  always_comb $display(p.Q[2:1]);
endmodule
class K#(int A);
  static int n;
  static function int f(); return n; endfunction
endclass
module top;
  I u(), w(), ar[2]();
  M m(u);
  virtual I v=u,va[2]='{u,w};
  int d,i;
  // CHECK-DAG: always_comb {top.u.s}
  // CHECK-DAG: @* {top.u.w}
  // CHECK-DAG: always_comb {top.u.w<1+1>, top.u.w<6+1>}
  // CHECK-DAG: @* {top.u.s}
  always @* $display($root.top.u.s);

  // CHECK-DAG: @* {top.ar[0].w}
  // CHECK-DAG: @* {top.ar[1].w}
  // CHECK-DAG: always_comb {top.ar[0].w<0+1>}
  // CHECK-DAG: always_comb {top.ar[1].w<1+1>}
  for(genvar k=0;k<2;k++) begin
    always @* $display(ar[k].w[k]);
    always_comb $display(ar[k].w[k]);
  end
  // CHECK-DAG: @* {K{{.*}}::n}
  // CHECK-DAG: always_comb {K{{.*}}::n}
  always @* $display(K#(1)::n);
  always_comb $display(K#(1)::f());
  // CHECK-DAG: @* {top.v}
  // CHECK-DAG: always_comb {top.v}
  // CHECK-DAG: @* {top.i, top.va}
  // CHECK-DAG: always_comb {top.i, top.va}
  // CHECK-DAG: always_comb {top.v}
  always @* $display(v.s);
  always_comb $display(v.s);
  always @* $display(va[i].s);
  always_comb $display(va[i].s);
  always_comb $display(v.cb.s);
  // CHECK-DAG: @* {top.v}
  // CHECK-DAG: always_comb {P::g, top.v}
  always @* $display(v.f()+v.p.x);
  always_comb if (0) $display(v.f()+v.p.x);
  // CHECK-DAG: @* {top.d, top.i}
  // CHECK-DAG: always_comb {top.d, top.i}
  initial @* v.w[i]=d;
  always_comb v.w[i]=d;
  function automatic void bump(inout int a); a++; endfunction
  // CHECK-DAG: @* {top.v}
  // CHECK-DAG: always_comb {top.v}
  initial @* bump(v.x);
  always_comb bump(v.x);
endmodule
