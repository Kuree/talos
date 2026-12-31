// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// The task can select an object that the caller does not name directly.
// The preceding copy changes the value that the task reads (8.4, 9.4.2.2).
class C;
  int x;
endclass
module top;
  C a = new, b = new, p, q;
  task automatic pick();
    fork p = q; join
  endtask
  initial #0 forever @* begin
    q = b;
    pick();
    $display("selected %0d", p.x);
  end
  initial begin
    p = a;
    q = a;
    #1 b.x = 7;
    #1 $display("done");
    $finish;
  end
endmodule
// CHECK: selected 7
// CHECK-NEXT: done
