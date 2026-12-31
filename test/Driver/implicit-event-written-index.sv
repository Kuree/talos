// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// A write before a read makes its index unsuitable for evaluation at
// the wait. A later write leaves the selection valid (9.4.2.2).
class C;
  int x;
endclass
module top;
  C fixed[2], q[$];
  int k, i, n;
  initial #0 forever @* begin
    k = 1;
    $display("fixed %0d at %0d", fixed[k].x, $time);
  end
  initial #0 forever @* begin
    $display("queue %0d at %0d", q[i].x, $time);
    i = 1;
    n++;
  end
  initial begin
    fixed[0] = new;
    fixed[1] = new;
    q = {fixed[0],fixed[1]};
    #1 fixed[0].x = 2;
    #1 fixed[0].x = 3;
    #1 fixed[1].x = 4;
    #1 $display("count %0d", n);
    $finish;
  end
endmodule
// CHECK-DAG: queue 2 at 1
// CHECK-DAG: fixed 4 at 3
// CHECK-DAG: queue 4 at 3
// CHECK: count 2
