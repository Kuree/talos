// RUN: talos -O0 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 9.4.2, 13.5.2: a write through a ref argument to a member or
// element of the value it names changes that value, and so what holds it: a
// wait on the argument and a wait on the holder's own name both wake. This
// holds for elements of queues, dynamic and associative arrays and class
// properties, and for an element removed from its array, which still exists
// for the subroutine, also when the whole array was replaced; nothing outside
// the subroutine sees that change.

typedef struct { int a; int b; } s_t;

class C;
  s_t uq[$];
  s_t s;
endclass

class K;
  task t(ref s_t r, input string n);
    fork
      begin @(r.b); $display("%0t %s r.b=%0d", $time, n, r.b); end
      begin #2 r.b = 5; end
    join
  endtask
  task w(ref s_t r);
    #2 r.b = 5;
  endtask
endclass

module top;
  s_t sq[$];
  s_t dq[];
  s_t aq[string];
  int qa[$][4];
  s_t rq[$];
  s_t rd[];
  time last;
  int sizes;
  C c;
  K k;
  task automatic e(ref int r[4], input string n);
    fork
      begin @(r[2]); $display("%0t %s r[2]=%0d", $time, n, r[2]); end
      begin #2 r[2] = 5; end
    join
  endtask
  always_comb begin
    last = $time;
    sizes = rq.size() + rd.size();
  end
  initial begin
    c = new;
    k = new;
    c.uq = '{'{0, 0}, '{0, 0}, '{0, 0}};
    sq = '{'{0, 0}, '{0, 0}};
    dq = new[3];
    aq["x"] = '{0, 0};
    aq["y"] = '{0, 0};
    qa = '{'{0, 0, 0, 0}, '{0, 0, 0, 0}};
    rq = '{'{0, 0}, '{0, 0}};
    rd = new[2];
    fork
      k.t(c.uq[0], "property queue");
      k.t(c.uq[2], "removed property queue");
      k.t(sq[0], "queue");
      k.t(dq[1], "dynamic");
      k.t(aq["x"], "associative");
      k.t(aq["y"], "removed associative");
      e(qa[0], "array");
      e(qa[1], "removed array");
      k.t(rq[1], "replaced queue");
      k.t(rd[1], "renewed dynamic");
      begin @(sq[0].b); $display("%0t plain sq[0].b", $time); end
      begin @(qa[0][2]); $display("%0t plain qa[0][2]", $time); end
      begin @(c.uq[0].b); $display("%0t plain c.uq[0].b", $time); end
      begin @(c.s.b); $display("%0t plain c.s.b", $time); end
      k.w(c.s);
    join_none
    #1 void'(c.uq.pop_back());
    aq.delete("y");
    void'(qa.pop_back());
    rq = '{'{0, 0}};
    rd = new[3];
    #4 $display("end last=%0t %p %p %p %p %p %p %p %p", last, c.uq, sq, dq, aq,
                qa, rq, rd, c.s);
  end
endmodule

// CHECK-DAG: 2 property queue r.b=5
// CHECK-DAG: 2 removed property queue r.b=5
// CHECK-DAG: 2 queue r.b=5
// CHECK-DAG: 2 dynamic r.b=5
// CHECK-DAG: 2 associative r.b=5
// CHECK-DAG: 2 removed associative r.b=5
// CHECK-DAG: 2 array r[2]=5
// CHECK-DAG: 2 removed array r[2]=5
// CHECK-DAG: 2 replaced queue r.b=5
// CHECK-DAG: 2 renewed dynamic r.b=5
// CHECK-DAG: 2 plain sq[0].b
// CHECK-DAG: 2 plain qa[0][2]
// CHECK-DAG: 2 plain c.uq[0].b
// CHECK-DAG: 2 plain c.s.b
// CHECK: end last=1 
