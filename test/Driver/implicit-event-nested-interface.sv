// RUN: talos %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// Both nested waits include the same virtual variable.
interface bus;
  int q[$] = {1, 2};
endinterface
module top;
  bus a(), b();
  virtual bus v;
  int z;
  initial #0 forever @* begin
    $display("outer %0d", $time);
    @* begin
      if (v != null) z = v.q[0];
      $display("inner %0d", $time);
    end
  end
  initial begin
    #1 a.q[0] = 3;
    #1 v = a;
    #1 b.q[0] = 4;
    #1 a.q[1] = 5;
    #1 b.q[1] = 6;
    #1 v = b;
    #1 v = null;
    #1 b.q[0] = 7;
    #1 $display("done");
    $finish;
  end
endmodule
// CHECK-NOT: {{.}}
// CHECK: outer 2
// CHECK-NEXT: inner 6
// CHECK-NEXT: outer 7
// CHECK-NEXT: done
