// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// The selected object and its method belong to the same elaborated
// instance of the virtual interface (IEEE 1800-2023 25.9).
interface port_if;
  class Item;
    int n;
    function int add(int i);
      return n + i;
    endfunction
  endclass
  Item obj = new;
endinterface

module top;
  port_if a(), b();
  class C;
    virtual port_if v;
    rand int x, k;
    constraint c { x == 2; k == v.obj.add(x); }
  endclass
  C c = new;
  int ok;
  initial begin
    a.obj.n = 3;
    b.obj.n = 7;
    c.v = a;
    ok = c.randomize();
    $display("a %0d %0d", ok, c.k);
    c.v = b;
    ok = c.randomize();
    $display("b %0d %0d", ok, c.k);
    b.obj = null;
    ok = c.randomize();
    $display("null %0d %0d", ok, c.k);
    // CHECK: a 1 5
    // CHECK-NEXT: b 1 9
    // CHECK-NEXT: null 0 9
  end
endmodule
