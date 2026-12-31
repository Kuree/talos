// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// What $strobe calls can change the mailboxes, semaphores and weak references
// that it makes, also through other handles, and read an element of a queue in
// an object through a const ref argument (IEEE 1800-2023 4.4.2.9, 13.5.2).
// CHECK: 7 2 6 1 5
// CHECK-NEXT: 7 2 6 1 5
// CHECK-NEXT: after 0
module top;
  class C;
    int q[$] = '{5};
  endclass
  C c = new;
  mailbox #(int) box = new;
  function automatic mailbox #(int) make(int v);
    mailbox #(int) m = new;
    void'(m.try_put(v));
    return m;
  endfunction
  function automatic int returned();
    mailbox #(int) m = make(7);
    int v;
    void'(m.try_get(v));
    return v;
  endfunction
  function automatic int in_queue();
    mailbox #(int) q[$];
    q.push_back(make(1));
    void'(q[0].try_put(2));
    return q[0].num();
  endfunction
  function automatic int recursive(semaphore s, int n);
    if (n == 0) return 0;
    s.put(1);
    return recursive(s, n - 1) + (s.try_get(1) ? n : 0);
  endfunction
  function automatic int keys();
    semaphore s = new;
    return recursive(s, 3);
  endfunction
  function automatic int cleared();
    weak_reference #(C) w = new(c);
    w.clear();
    return w.get() == null;
  endfunction
  function automatic int value(const ref int v);
    return v;
  endfunction
  function automatic int element();
    return value(c.q[0]);
  endfunction
  initial begin
    repeat (2) begin
      $strobe("%0d %0d %0d %0d %0d", returned(), in_queue(), keys(), cleared(),
              element());
      #1;
    end
    $display("after %0d", box.num());
  end
endmodule
