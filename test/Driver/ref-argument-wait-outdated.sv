// RUN: talos -O0 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 13.5.2: an element removed from its array keeps existing for
// the subroutine whose ref argument names it, so a write through the argument
// changes what a wait on it reads (9.4.2). A ref argument naming the queue a
// class property holds names the property: assigning the property wakes a
// wait on the argument after the queue has changed in place (9.4.3).

class C;
  int q[$];
endclass

class K;
  task t(ref int q[$]);
    wait (q[1] == 9);
    $display("property %0t", $time);
  endtask
endclass

module top;
  int q[$];
  int a[string];
  C c = new;
  K k = new;
  task automatic removed(ref int r, input string n);
    fork
      begin @(r); $display("%s %0d %0t", n, r, $time); end
      begin #2 r = 5; end
    join
  endtask
  initial begin
    q = '{10, 20, 30};
    a["k"] = 1;
    c.q = '{0, 0};
    fork
      removed(q[1], "queue");
      removed(a["k"], "associative");
      k.t(c.q);
    join_none
    #1 q.delete(1); a.delete("k"); c.q.push_back(1);
    #1 c.q = '{0, 9};
    #1 $display("end %p %0d", q, a.num());
  end
endmodule

// CHECK-DAG: queue 5 2
// CHECK-DAG: associative 5 2
// CHECK-DAG: property 2
// CHECK: end '{10, 30} 0
