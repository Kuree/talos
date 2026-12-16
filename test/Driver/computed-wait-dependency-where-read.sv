// RUN: talos -O1 %s -o %t && %t | FileCheck %s

// IEEE 1800-2023 9.4.2, 15.5.3: a wait whose condition reads an event or an
// object member only on one side of a short-circuit operator, at an index the
// wait point cannot read again, still wakes when that event is triggered or
// that member changes.

class C;
  event ev;
  int n;
endclass

module top;
  event e[2];
  C q[$];
  int j = 1;
  int k = 5;
  initial begin
    #1 wait (j == 0 || e[j].triggered);
    $display("%0t array", $time);
  end
  initial begin
    #1 wait (k < q.size() && q[k].ev.triggered);
    $display("%0t queue", $time);
  end
  initial begin
    #1 wait (k < q.size() && q[k].n == 3);
    $display("%0t member", $time);
  end
  initial begin
    C x;
    x = new;
    #2 -> e[1];
    q.push_back(x);
    k = 0;
    #1 -> x.ev;
    #1 x.n = 3;
    #2 $finish;
  end
endmodule

// CHECK: 2 array
// CHECK-NEXT: 3 queue
// CHECK-NEXT: 4 member
