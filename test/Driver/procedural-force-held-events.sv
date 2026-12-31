// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// An event expires even when the wait also follows a ref argument or
// replacement of the container holding the event (4.9.2, 15.5.3).
class Box;
  event e[1];
  int q[1][$];
  mailbox #(int) m = new;
endclass
module top;
  Box h;
  event ev, items[$];
  int x, a, b, c;
  function automatic int read();
    return h.e[0].triggered + h.q[0][0] + h.m.num();
  endfunction
  function automatic bit fired();
    return items[0].triggered;
  endfunction
  class Driver;
    task install(ref static int v);
      force a = v + ev.triggered;
    endtask
  endclass
  Driver driver;
  initial begin
    driver = new;
    h = new;
    h.q[0] = '{2};
    items = '{ev};
    ->ev;
    driver.install(x);
    assign b = read();
    force c = fired();
    #1 #0 $display("%0d", a);
    ->ev;
    ->h.e[0];
    #0 $display("%0d %0d %0d", a,b,c);
    #1 #0 $display("%0d %0d %0d", a,b,c);
    h.q[0][0] = 5;
    #1 $display("%0d", b);
    h.m.put(10);
    #1 $display("%0d", b);
    // CHECK: 0
    // CHECK-NEXT: 1 3 1
    // CHECK-NEXT: 0 2 0
    // CHECK-NEXT: 5
    // CHECK-NEXT: 6
  end
endmodule
