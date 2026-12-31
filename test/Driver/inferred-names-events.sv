// RUN: talos -emit-talos %s | talos-opt --talos-sim-prepare --test-talos-inferred-waits -o /dev/null | FileCheck %s

class C; int x; endclass
module top;
  int q[$], i;
  C p;
  // CHECK: @* {top.t.r}
  task automatic t(ref int r); @* $display(r); endtask
  initial t(p.x);
  initial begin q='{1,2,3}; fork t(q[2]); join_none #1 q.push_front(0); end

  event f,e[2][2],events[$];
  // CHECK-NEXT: @* {trigger top.f}
  // CHECK-NEXT: always_comb {trigger top.f}
  always @* $display(f.triggered);
  always_comb $display(f.triggered);
  // CHECK-NEXT: @* {top.i, trigger top.e}
  // CHECK-NEXT: always_comb {top.i, trigger top.e<128+128>}
  always @* $display(e[1][i].triggered);
  always_comb $display(e[1][i].triggered);

  function automatic bit ready(input event a);
    event local_copy = a;
    return local_copy.triggered;
  endfunction
  function automatic bit test(const ref event a); return a.triggered; endfunction
  // CHECK-NEXT: always_comb {trigger top.events[0]}
  // CHECK-NEXT: always_comb {trigger top.events[1]}
  always_comb $display(ready(events[0]));
  always_comb $display(test(events[1]));

  bit [7:0] a,d;
  bit clk;
  clocking cb @(posedge clk); input d; endclocking
  // CHECK-NEXT: always_comb {sample top.a<1+1>}
  always_comb if(0) $display($sampled(a[1]));
  // CHECK-NEXT: always_comb {sample top.cb.d.$sampled<1+1>}
  always_comb begin automatic bit tmp=cb.d[1]; $display(tmp); end
  bit gate;
  // CHECK-NEXT: always_comb {sample top.a<1+2>, top.a<7+1>}
  always_comb if(0) $display($past(a[2:1],2,gate,@(posedge clk)),
                             $sampled(const'(a[7])));
endmodule
