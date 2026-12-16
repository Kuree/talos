// RUN: talos -O0 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 13.5.2, 9.4.2: a ref argument bound to an element of a queue,
// a dynamic array or an associative array names that element. A wait on the
// argument wakes when the element changes, whether a module task or a class
// method waits and whether a variable or a class property holds the array; a
// store to another element of the array is no change of it.

class C;
  int q[$];
  task w(ref int r, input string n);
    wait (r == 2);
    $display("%s %0t", n, $time);
  endtask
endclass

module top;
  int q[$];
  int d[];
  int a[string];
  C c = new;
  task automatic e(ref int r, input string n);
    @(r);
    $display("%s %0t", n, $time);
  endtask
  initial begin
    q = '{0, 0};
    d = new[2];
    a["k"] = 0;
    c.q.push_back(0);
    fork
      e(q[1], "queue");
      e(d[1], "dynamic");
      e(a["k"], "associative");
      c.w(c.q[0], "property");
    join_none
    #1 q[0] = 1; d[0] = 1; a["j"] = 1; c.q[0] = 1;
    #1 q[1] = 2;
    #1 c.q[0] = 2;
    #1 d[1] = 3;
    #1 a["k"] = 4;
    #1 $display("end");
  end
endmodule

// CHECK: queue 2
// CHECK-NEXT: property 3
// CHECK-NEXT: dynamic 4
// CHECK-NEXT: associative 5
// CHECK-NEXT: end
