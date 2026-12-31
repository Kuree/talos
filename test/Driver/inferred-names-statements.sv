// RUN: talos -emit-talos %s | talos-opt --talos-sim-prepare --test-talos-inferred-waits -o /dev/null | FileCheck %s

module top;
  int i,j,n,z,d,k,n1,z1;
  bit [7:0] a,b;
  // CHECK: @* {top.d, top.i, top.j}
  // CHECK-NEXT: always_comb {top.d, top.i}
  initial @* begin n++; z+=d; a[i]=j++; end
  always_comb begin n1++; z1+=d; b[i]=k++; end
  // CHECK-NEXT: @* {top.j}
  initial @* $display(j++);
  typedef struct { bit x,y; } pair_t;
  pair_t rec;
  bit [1:0] word;
  bit [7:0] p,q,r,s;
  bit w,x,y,t;
  // CHECK-NEXT: @* {top.i, top.rec}
  // CHECK-NEXT: always_comb {top.i, top.rec}
  initial @* '{p[i],w}=rec;
  always_comb '{q[i],x}=rec;
  // CHECK-NEXT: @* {top.i, top.word}
  // CHECK-NEXT: always_comb {top.i, top.word}
  initial @* {>>{r[i],y}}=word;
  always_comb {>>{s[i],t}}=word;
  // CHECK-NEXT: @* {top.a, top.d}
  // CHECK-NEXT: @* {top.a, top.tmp}
  initial @* begin
    automatic int tmp=d;
    @* $display(tmp+a);
  end
  // CHECK-NEXT: @* {top.d, top.i, trigger top.e}
  event e[2],f;
  initial @* fork
    $display(e[i].triggered);
    @(a) $display(d);
  join
  // CHECK-NEXT: @* {top.d}
  initial @* if(0) wait(f.triggered); else #t $display(d);
  // CHECK-NEXT: @* {top.d, top.i}
  // CHECK-NEXT: always_comb {top.d}
  initial @* assert(d) $display(i);
  always_comb assert(d) $display(i);
  // CHECK-NEXT: @* {top.d}
  // CHECK-NEXT: always_comb {}
  int u;
  initial @* if(d==1) d<=2;
  always_comb if(u==1) u<=2;
  // CHECK-NEXT: @* {top.d, top.z}
  initial @* begin $display(d); @(i) $display(z); end
endmodule
