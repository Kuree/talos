// RUN: talos %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// IEEE 1800-2023 9.4.2: an assignment of the value that an array already has is
// no event. The variable still has a copy of its own, and an element that a ref
// argument names is outdated by the assignment (7.10.3).
module top;
  int q[$] = {1, 2}, r[$], d[] = '{1};
  string s[$] = {"a", "b"};
  int a[int];
  int y;
  always @* begin
    y = q[0] + d[0] + s[0].len() + a[1];
    $display("run %0d", $time);
  end
  task automatic change(ref int element);
    #2 element = 7;
  endtask
  initial begin
    #1 q = {3, 4};
    #1 q = q;
    d = d;
    s = {"a", "b"};
    a = a;
    #1 r = q;
    q = r;
    #1 r[0] = 5;
    #1 q[0] = 6;
    #1 s = {"ab", "b"};
    #1 a = '{1: 2};
    fork change(q[0]); join_none
    #1 q = q;
    #2 $display("end %0d %0d %0d", $time, q[0], r[0]);
    $finish;
  end
endmodule

// CHECK: run 1
// CHECK-NEXT: run 5
// CHECK-NEXT: run 6
// CHECK-NEXT: run 7
// CHECK-NEXT: end 10 6 5
