// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// IEEE 1800-2023 9.2.2.2.1, 9.4.2.2: names in code that never runs or in a
// size query count: the fields of the running object, an event, and what a
// function reads in always_comb. A virtual interface that only selects a
// target adds its index and nothing else.
package P;
  int x;
  function automatic int f(); return x; endfunction
endpackage
interface I; bit [3:0] data; endinterface
class C;
  int x, sizes, dead;
  task size(); forever @* begin void'($bits(x)); sizes++; end endtask
  task never(); forever @* begin if (0) $display("%d",x); dead++; end endtask
endclass
module top;
  event e;
  I a(), b();
  virtual I v=a;
  C c=new;
  int i, call, comb, star, target, queue, q[$]='{0};
  bit d=1;
  always_comb begin if (0) $display("%d",P::f()); call++; end
  always_comb begin if (0) $display("%d",e.triggered); comb++; end
  initial #0 forever @* begin if (0) $display("%d",e.triggered); star++; end
  always_comb begin if (0) $display("%p",q); queue++; end
  initial #0 forever @* begin v.data[i]=d; target++; end
  initial fork c.size(); c.never(); join_none
  task automatic show();
    #1 $display("%0d %0d %0d | %0d %0d | %0d %0d",call,comb,star,c.sizes,
                c.dead,target,queue);
  endtask
  initial begin
    show();
    P::x=1; show();
    ->e; show();
    c.x=1; q[0]=1; show();
    v=b; show();
    i=1; show();
    $display("%b %b",a.data,b.data);
    $finish(0);
  end
endmodule
// CHECK: 1 1 0 | 0 0 | 0 1
// CHECK-NEXT: 2 1 0 | 0 0 | 0 1
// CHECK-NEXT: 2 2 1 | 0 0 | 0 1
// CHECK-NEXT: 2 2 1 | 1 1 | 0 2
// CHECK-NEXT: 2 2 1 | 1 1 | 0 2
// CHECK-NEXT: 2 2 1 | 1 1 | 1 2
// CHECK-NEXT: 0000 0010
