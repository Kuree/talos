// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

interface Bus;
  class Leaf; int x = 7; endclass
  class Holder; Leaf p = new; endclass
  Holder o = new;
endinterface
module top;
  Bus a(), b();
  class C;
    virtual Bus h;
    rand int y;
    constraint c { if (h.o.p != null) y == h.o.p.x; else y == 44; }
  endclass
  C t = new;
  int ok;
  initial begin
    b.o.p = null;
    t.h = b;
    ok = t.randomize();
    $display("%0d %0d", ok, t.y);
    t.h = a;
    ok = t.randomize();
    $display("%0d %0d", ok, t.y);
  end
endmodule
// CHECK: 1 44
// CHECK-NEXT: 1 7
