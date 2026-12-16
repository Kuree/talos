// RUN: talos -O1 %s -o %t && %t | FileCheck %s

// IEEE 1800-2023 9.4.3: a wait condition calling try_peek, try_get or try_put
// of a mailbox, or try_get of a semaphore, is evaluated again when a message
// or a key is put or taken, also through a function and for an object of a
// class that extends mailbox or semaphore.

class keys extends semaphore;
  function new(); super.new(0); endfunction
endclass

module top;
  mailbox #(int) peeked = new;
  mailbox #(int) taken = new;
  mailbox #(int) bounded = new(1);
  mailbox #(int) called = new;
  semaphore plain = new(0);
  keys derived = new;
  int p, t, c;
  function automatic bit ready();
    int v;
    return called.try_peek(v) > 0;
  endfunction
  initial begin
    #1 wait (peeked.try_peek(p) != 0);
    $display("%0t peek %0d", $time, p);
  end
  initial begin
    #1 wait (taken.try_get(t) != 0);
    $display("%0t get %0d num %0d", $time, t, taken.num());
  end
  initial begin
    bounded.put(1);
    #1 wait (bounded.try_put(2) != 0);
    $display("%0t put", $time);
  end
  initial begin
    #1 wait (ready());
    $display("%0t called", $time);
  end
  initial begin
    #1 wait (plain.try_get(1) != 0);
    $display("%0t plain", $time);
  end
  initial begin
    #1 wait (derived.try_get(2) != 0);
    $display("%0t derived", $time);
  end
  initial begin
    #2 peeked.put(5);
    #1 taken.put(6);
    #1 void'(bounded.try_get(c));
    #1 called.put(7);
    #1 plain.put(1);
    #1 derived.put(1);
    #1 derived.put(1);
    #2 $finish;
  end
endmodule

// CHECK: 2 peek 5
// CHECK-NEXT: 3 get 6 num 0
// CHECK-NEXT: 4 put
// CHECK-NEXT: 5 called
// CHECK-NEXT: 6 plain
// CHECK-NEXT: 8 derived
