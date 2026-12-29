// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// Lookup starts in the declared class of the selected instance's object
// and follows its base classes (IEEE 1800-2023 8.13, 8.14, 25.9).
interface port_if;
  class Base;
    int bias;
    function int add(int i);
      return i + bias;
    endfunction
  endclass
  class Middle extends Base;
    function int add(int i);
      return i + bias + 10;
    endfunction
  endclass
  class Item extends Middle;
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
    a.obj.bias = 3;
    b.obj.bias = 7;
    c.v = a;
    ok = c.randomize();
    $display("a %0d %0d", ok, c.k);
    c.v = b;
    ok = c.randomize();
    $display("b %0d %0d", ok, c.k);
    // CHECK: a 1 15
    // CHECK-NEXT: b 1 19
  end
endmodule
