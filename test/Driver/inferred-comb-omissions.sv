// RUN: talos -emit-sim %s -o %t 2>&1 | FileCheck %s --implicit-check-not='warning:'

package P; class C; int x; endclass C p; endpackage
`define TWO always_comb a=p.x; always_latch b=q.x;
module top;
  P::C p,q;
  int a,b,c,d,i;
  `TWO
  always_comb c=(i==0 ? p : q).x;
  always_comb d=P::p.x;
  function automatic int add(int a,b); return a+b; endfunction
  always_comb $display(add(.b(q.x),.a(p.x)));
  for(genvar k=0;k<2;k++) begin
    always_comb $display(p.x);
  end
endmodule
// CHECK-DAG: warning: this always_comb runs only once, because it does not react to changes of 'p.x'
// CHECK-DAG: warning: this always_latch runs only once, because it does not react to changes of 'q.x'
// CHECK-DAG: warning: always_comb does not react to changes of '(i==0 ? p : q).x'
// CHECK-DAG: warning: this always_comb runs only once, because it does not react to changes of 'P::p.x'
// CHECK-DAG: warning: this always_comb runs only once, because it does not react to changes of 'q.x'
// CHECK-DAG: warning: this always_comb runs only once, because it does not react to changes of 'p.x'
