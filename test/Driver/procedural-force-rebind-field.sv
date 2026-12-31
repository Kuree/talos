// RUN: talos -O3 %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// Both the object and its queue can change during evaluation (10.6).
class Item;
  int q[$];
endclass
module top;
  Item a, b, h, c;
  int d, z;
  function automatic int swap();
    int val = h.q[0];
    h = b;
    return val;
  endfunction
  function automatic int increment();
    int val = c.q[0] + 1;
    c.q = '{val};
    return val;
  endfunction
  initial begin
    a = new;
    b = new;
    c = new;
    h = a;
    a.q = '{1};
    b.q = '{2};
    c.q = '{3};
    force d = swap();
    assign z = increment();
    #1 $display("%0d %0d", d, z);
    b.q[0] = 5;
    c.q[0] = 6;
    #1 $display("%0d %0d", d, z);
    // CHECK: 1 4
    // CHECK-NEXT: 5 7
  end
endmodule
