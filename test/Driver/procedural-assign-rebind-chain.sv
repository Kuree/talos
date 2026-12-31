// RUN: talos -O3 %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// The wait follows both the new intermediate object and the queue (10.6).
class Item;
  int x;
endclass
class Holder;
  Item p;
endclass
module top;
  Holder h;
  Item a, b;
  int d, q[$] = '{0};
  function automatic int f();
    int t = h.p.x + q[0];
    h.p = b;
    return t;
  endfunction
  initial begin
    a = new;
    b = new;
    h = new;
    a.x = 1;
    b.x = 2;
    h.p = a;
    assign d = f();
    #1 a.x = 3;
    #1 $display("%0d", d);
    b.x = 5;
    #1 $display("%0d", d);
    q[0] = 2;
    #1 $display("%0d", d);
    // CHECK: 1
    // CHECK-NEXT: 5
    // CHECK-NEXT: 7
  end
endmodule
