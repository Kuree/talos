// RUN: talos %s -o %t
// RUN: %t | FileCheck %s

// 9.4.2.2 example 4, 25.9. The two waits read the same handle and
// selected member. Binding the inner observer leaves the handle unchanged.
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
// CHECK: outer 2
// CHECK-NEXT: inner 4
// CHECK-NEXT: outer 6
// CHECK-NEXT: inner 7
// CHECK-NEXT: done
