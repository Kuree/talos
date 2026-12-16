// RUN: talos -O0 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 9.4.2, 9.4.3, 13.5.2: a wait or an event control in a method
// that reads the whole of a dynamic array through a ref argument wakes when
// its elements change in place, by a method or by an element write, as when
// it reads the variable.

typedef struct {
  int q[$];
  int n;
} s_t;

class K;
  task sum(ref int r[$], input string name);
    wait (r.sum() == 9) $display("%0t %s", $time, name);
  endtask
  task changed(ref int r[$], input string name);
    @(r.sum()) $display("%0t %s sum=%0d", $time, name, r.sum());
  endtask
  task most(ref int r[], input string name);
    wait (r.max().size() == 1 && r.max()[0] == 7) $display("%0t %s", $time, name);
  endtask
  task member(ref s_t r, input string name);
    wait (r.q.sum() == 9) $display("%0t %s", $time, name);
  endtask
  task keys(ref int r[string], input string name);
    wait (r.sum() == 9) $display("%0t %s", $time, name);
  endtask
endclass

module top;
  int a[$], b[$], c[$], d[$], e[];
  int m[string];
  s_t s;
  K k = new;
  initial begin
    a = '{0}; b = '{0}; c = '{0}; d = '{1}; e = new[2];
    fork
      k.sum(a, "push");
      k.sum(b, "element");
      k.changed(c, "changed");
      k.sum(d, "assigned");
      k.most(e, "most");
      k.member(s, "member");
      k.keys(m, "keys");
    join_none
    #1 c.push_back(0);
    #1 a.push_back(9); b[0] = 9; c[0] = 3; d = '{4, 5}; e[1] = 7;
       s.q.push_back(9); m["x"] = 9;
    #1 $display("%0t end", $time);
    $finish;
  end
endmodule

// CHECK-NOT: {{^1 }}
// CHECK-DAG: 2 push
// CHECK-DAG: 2 element
// CHECK-DAG: 2 changed sum=3
// CHECK-DAG: 2 assigned
// CHECK-DAG: 2 most
// CHECK-DAG: 2 member
// CHECK-DAG: 2 keys
// CHECK: 3 end
