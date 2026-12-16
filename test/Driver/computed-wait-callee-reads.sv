// RUN: talos -O1 %s -o %t && %t | FileCheck %s

// IEEE 1800-2023 9.4.2: changing an object data member, an aggregate element
// or the size of a dynamically sized array that a method or function called
// in an event expression or wait condition reads reevaluates the expression.
// That holds for whichever objects and arrays the call reaches: through a
// virtual method and super, a loop over the elements of a queue, recursion
// down a list, a variable of the module, and a method of the task's own
// object. A wait made again in a loop watches what the call read just before
// it.

class N;
  int v;
  N next;
  function int len();
    return next == null ? 1 : 1 + next.len();
  endfunction
endclass

class C;
  N q[$];
  int m[string];
  virtual function int sum();
    int s = 0;
    foreach (q[i])
      s += q[i].v;
    return s;
  endfunction
  function bit has(string k);
    return m.exists(k);
  endfunction
endclass

class W;
  int q[$];
  function int sz();
    return q.size();
  endfunction
  task run();
    wait (sz() == 2);
    $display("%0t g", $time);
  endtask
endclass

class D extends C;
  int extra;
  virtual function int sum();
    return extra + super.sum();
  endfunction
endclass

module top;
  C c, h;
  D d;
  W w;
  N a, b, list;
  int mq[$];
  int n;

  function automatic int f(C x);
    return x.q.size() + mq.size();
  endfunction

  initial begin
    c = new;
    d = new;
    a = new;
    b = new;
    list = new;
    w = new;
    c.q.push_back(a);
    c.q.push_back(b);
    h = c;
  end

  // CHECK: 12 a
  // CHECK-NEXT: 15 b
  initial begin
    #10 wait (h.sum() == 5);
    $display("%0t a", $time);
    wait (h.sum() == 7);
    $display("%0t b", $time);
  end
  initial begin
    #11 a.v = 2;
    #1 b.v = 3;
    #1 h = d;
    #1 d.q.push_back(a);
    #1 d.extra = 5;
  end

  // CHECK-NEXT: 23 c
  initial begin
    #20 wait (list.len() == 3);
    $display("%0t c", $time);
  end
  initial begin
    #21 list.next = new;
    #1 list.next.v = 1;
    #1 list.next.next = new;
  end

  // CHECK-NEXT: 32 d
  initial begin
    #30 wait (f(c) == 4);
    $display("%0t d", $time);
  end
  initial begin
    #31 mq.push_back(1);
    #1 c.q.push_back(b);
  end

  // CHECK-NEXT: 42 e
  initial begin
    #40 @(c.has("k"));
    $display("%0t e", $time);
  end
  initial begin
    #41 c.m["j"] = 1;
    #1 c.m["k"] = 1;
  end

  // CHECK-NEXT: 51 f 1
  // CHECK-NEXT: 52 f 2
  initial begin
    #50 repeat (2) begin
      wait (f(c) > n + 4);
      n++;
      $display("%0t f %0d", $time, n);
    end
  end
  initial begin
    #51 mq.push_back(1);
    #1 mq.push_back(1);
  end

  // CHECK-NEXT: 62 g
  initial #60 w.run();
  initial begin
    #61 w.q.push_back(1);
    #1 w.q.push_back(1);
  end
endmodule
