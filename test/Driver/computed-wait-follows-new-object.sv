// RUN: talos -O1 %s -o %t && %t | FileCheck %s

// IEEE 1800-2023 9.4.2, 9.4.3: an event expression or wait condition is
// evaluated on the values its operands have now. When a variable it reads
// gets another queue or object, a later change made inside that new queue or
// object still changes the expression, so the wait sees it. Each of these
// waits starts while the variable holds an empty queue, a null handle or an
// object that is replaced before the change that ends the wait.

class I;
  int x;
endclass

class C;
  int x;
  I inner;
  function new();
    inner = new;
  endfunction
endclass

module top;
  int q[$];
  int d[$];
  C h;

  // CHECK: size 2
  initial begin
    wait (q.size() == 2);
    $display("size %0t", $time);
  end
  // CHECK-NEXT: x 3
  initial begin
    #1;
    @(h.x);
    $display("x %0t", $time);
  end
  // CHECK-NEXT: inner 5
  initial begin
    #1;
    @(h.inner.x);
    $display("inner %0t", $time);
  end
  // CHECK-NEXT: sum 7
  initial begin
    #1;
    @(d.sum());
    $display("sum %0t", $time);
  end
  initial begin
    h = new;
    #1 q.push_back(1);
    #1 q.push_back(2);
    // A new object whose x is equal: no change yet.
    h = new;
    #1 h.x = 5;
    // A new inner object whose x is equal: no change yet.
    #1 h.inner = new;
    #1 h.inner.x = 4;
    // A new queue with an equal sum: no change yet.
    #1 d = '{0, 0};
    #1 d[1] = 6;
  end
  initial #20 $finish;
endmodule
