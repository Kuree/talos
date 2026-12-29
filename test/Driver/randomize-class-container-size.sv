// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// Resize first, solve only retained objects, and publish everything on
// success (IEEE 1800-2023 18.4, 18.5.7.1, 18.6.3).
module top;
  class Item;
    rand int x = 99;
    int goal;
    constraint c { x == goal; x > 0; }
  endclass
  class Box;
    rand Item a[];
    rand Item q[$:2];
    int n = 1;
    constraint sizes { a.size() == 3; q.size() == n; }
  endclass
  Box b = new;
  Item x = new, y = new, z = new;
  int ok;
  initial begin
    b.a = '{x};
    b.q = '{y, z};
    x.goal = 4;
    ok = b.randomize();
    $display("ok=%0d sizes=%0d,%0d values=%0d,%0d,%0d", ok,
             b.a.size(), b.q.size(), x.x, y.x, z.x);
    // CHECK: ok=0 sizes=1,2 values=99,99,99
    y.goal = 7;
    ok = b.randomize();
    $display("ok=%0d sizes=%0d,%0d values=%0d,%0d,%0d", ok,
             b.a.size(), b.q.size(), x.x, y.x, z.x);
    // CHECK-NEXT: ok=1 sizes=3,1 values=4,7,99
    $display("retained=%0d null=%0d", b.a[0] == x && b.q[0] == y,
             b.a[1] == null && b.a[2] == null);
    // CHECK-NEXT: retained=1 null=1
    // A queue with upper bound 2 cannot have four elements (7.10.5).
    b.n = 4;
    ok = b.randomize();
    $display("ok=%0d queue=%0d", ok, b.q.size());
    // CHECK-NEXT: ok=0 queue=1
  end
endmodule
