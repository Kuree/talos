// RUN: talos -emit-talos %s | talos-opt --talos-sim-prepare --test-talos-inferred-waits -o /dev/null | FileCheck %s
// RUN: talos --two-state -emit-talos %s | talos-opt --talos-sim-prepare --test-talos-inferred-waits -o /dev/null | FileCheck %s --check-prefix=TWO

class C; static int q[$]; endclass
module top;
  int b,d,k,i,b1; int m1[byte];
  int m[byte];
  // CHECK: @* {top.b1, top.d}
  // CHECK-NEXT: always_comb {top.b<1+2>, top.b<5+2>, top.d}
  initial @* begin $display(b1[6:1]); b1[4:3]=d; end
  always_comb begin $display(b[6:1]); b[4:3]=d; end
  // CHECK-NEXT: @* {top.d, top.k, top.m1}
  // CHECK-NEXT: always_comb {top.d, top.k, top.m}
  initial @* begin $display(m1[k]); m1[3]=d; end
  always_comb begin $display(m[k]); m[3]=d; end

  typedef struct { int x; } inner;
  typedef struct { inner d[2]; int z; } outer;
  outer A[3];
  int B[2][2];
  C c;
  // CHECK-NEXT: @* {C::q, top.A, top.i}
  // CHECK-NEXT: always_comb {C::q[0], top.A<192+64>, top.i}
  always @* $display(A[2].d[i].x+c.q[0]);
  always_comb $display(A[2].d[i].x+c.q[0]);
  // CHECK-NEXT: @* {top.B}
  // CHECK-NEXT: always_comb {top.B<64+64>}
  initial @* for(int j=0;j<2;j++) $display(B[1][j]);
  always_comb for(int j=0;j<2;j++) $display(B[1][j]);
  // CHECK-NEXT: @* {top.B, top.d}
  // CHECK-NEXT: always_comb {top.d}
  initial @* foreach(B[j]) $display(d);
  always_comb foreach(B[j]) $display(d);
  // CHECK-NEXT: @* {top.B, top.i}
  // CHECK-NEXT: always_comb {top.B<0+64>, top.i}
  always @* $display(B[0][i]);
  always_comb $display(B[0][i]);

  union packed {bit [7:0] b; logic [7:0] raw;} u;
  // Both arms are two-state here, so no conversion is left to compare.
  // TWO: @* {top.u}
  // TWO-NEXT: always_comb {top.u<0+1>, top.u<5+1>}
  // TWO-NEXT: @* {top.u}
  // CHECK-NEXT: @* {top.u}
  // CHECK-NEXT: always_comb {top.u bits<5+1>, top.u<0+1>}
  // CHECK-NEXT: @* {top.u bits<5+1>}
  always @* $display(u.b[5]+u.raw[0]);
  always_comb $display(u.b[5]+u.raw[0]);
  always @* $display(u.b[5]);
  int q[$];
  // CHECK-NEXT: @* {top.d, top.m, top.q}
  // CHECK-NEXT: always_comb {top.d, top.m[-1], top.q[2]<3+3>}
  always @* if (0) $display(q[2][5:3]+m[-1]); else $display(d);
  always_comb if (0) $display(q[2][5:3]+m[-1]); else $display(d);
  // CHECK-NEXT: @* {top.m, top.q}
  // CHECK-NEXT: always_comb {top.m[0], top.q[0]}
  always @* $display(q[0]+m[0]);
  always_comb $display(q[0]+m[0]);
  // CHECK-NEXT: @* {top.q}
  // CHECK-NEXT: always_comb {top.q[0], top.q[1]}
  // CHECK-NEXT: @* {top.q}
  // CHECK-NEXT: always_comb {top.q[1], top.q[2]}
  always @* $display(q[0]+q[1]);
  always_comb $display(q[0]+q[1]);
  always @* $display(q[1]+q[2]);
  always_comb $display(q[1]+q[2]);
endmodule
