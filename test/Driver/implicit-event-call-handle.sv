// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// Changing the field cannot start the task that copies the handle.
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
// CHECK-NOT: {{.}}
// CHECK: done
