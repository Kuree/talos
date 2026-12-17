// RUN: talos -O0 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 9.4.2, 9.4.3: a wait or an event control that reads the
// whole of a dynamic array held in a class property (8.4) wakes when its
// elements change in place, by an element write or a method, as when it
// reads a variable.

class K;
  int q[$];
  int d[];
  int a[string];
  task sum(input string name);
    wait (q.sum() == 5) $display("%0t %s", $time, name);
  endtask
  task dynamic(input string name);
    wait (d.sum() == 5) $display("%0t %s", $time, name);
  endtask
  task keys(input string name);
    @(a.sum()) $display("%0t %s sum=%0d", $time, name, a.sum());
  endtask
endclass

module top;
  K pushed = new, written = new, other = new, dyn = new, assoc = new, m = new;
  K late;
  initial begin
    pushed.q = '{0}; written.q = '{0, 0}; other.q = '{0, 0}; dyn.d = new[2];
    assoc.a["x"] = 0;
    m.q = '{0, 0};
    fork
      pushed.sum("push");
      written.sum("element");
      dyn.dynamic("dynamic");
      assoc.keys("keys");
      begin wait (m.q.sum() == 5) $display("%0t handle", $time); end
      begin
        wait (late != null && late.q.sum() == 5) $display("%0t null first", $time);
      end
    join_none
    #1 other.q[1] = 5;
    #1 pushed.q.push_back(5); written.q[1] = 5; dyn.d[0] = 5; assoc.a["y"] = 4;
       m.q[0] = 5;
    #1 late = other;
    #1 $display("%0t end", $time);
    $finish;
  end
endmodule

// CHECK-NOT: {{^1 }}
// CHECK-DAG: 2 push
// CHECK-DAG: 2 element
// CHECK-DAG: 2 dynamic
// CHECK-DAG: 2 keys sum=4
// CHECK-DAG: 2 handle
// CHECK-DAG: 3 null first
// CHECK: 4 end
