// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// Equal values on different objects distinguish an explicit event from
// rebinding the variable. A running task keeps its original receiver.
class Base;
  int x;
endclass
class C extends Base;
  int x;
  C link;
  function int f(int k); return x+k; endfunction
  function void up(); super.x++; endfunction
  task watch();
    forever @* $display("task %0d %0d", $time, x+this.x+super.x);
  endtask
  task chain();
    forever @* $display("link %0d %0d", $time, this.link.x);
  endtask
endclass

module top;
  C a=new, b=new, p=a;
  int d, s, c, m, e, w, guard, bare, latch_count;
  int xs, xc, xg, xl, xbare;
  initial #0 forever @* begin xs=p.x; s++; end
  always_comb begin xc=p.x; c++; end
  always_comb begin void'(p.f(d)); m++; end
  always @(p.x) e++;
  initial begin wait(p.x==7); w++; end
  always_comb if (p!=null) begin xg=p.x; guard++; end
  always_latch if (p!=null) begin xl=p.x; latch_count++; end
  initial #0 forever @* begin xbare=(p!=null); bare++; end

  task automatic show();
    #1 $display("runs %0d %0d %0d %0d %0d %0d %0d %0d",
                s,c,m,e,w,guard,latch_count,bare);
  endtask
  initial begin
    a.link=a;
    fork p.watch(); p.chain(); join_none
    show();
    p=b; show();
    a.x=3; show();
    a.up(); show();
    b.x=7; show();
    a.link=b; show();
    d=5; show();
    $finish(0);
  end
endmodule

// CHECK: runs 0 1 1 0 0 1 1 0
// CHECK-NEXT: runs 1 1 1 0 0 2 2 1
// CHECK-NEXT: task 2 6
// CHECK-NEXT: runs 1 1 1 0 0 2 2 1
// CHECK-NEXT: task 3 7
// CHECK-NEXT: runs 1 1 1 0 0 2 2 1
// CHECK-NEXT: runs 1 1 1 1 1 2 2 1
// CHECK-NEXT: link 5 7
// CHECK-NEXT: runs 1 1 1 1 1 2 2 1
// CHECK-NEXT: runs 1 1 2 1 1 2 2 1
