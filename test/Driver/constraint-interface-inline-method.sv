// RUN: talos --vpi=full %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// One inline call site can execute the method of either interface
// instance (IEEE 1800-2023 18.7, 25.9).
interface port_if;
  class Item;
    int bias;
    function int add(int i);
      return i + bias;
    endfunction
    virtual function int sub(int i);
      return i - bias;
    endfunction
  endclass
  Item obj = new;
endinterface

module top;
  port_if a(), b();
  class C;
    virtual port_if v;
    rand int x, k, d;
    constraint c { x == 2; }
  endclass
  C c = new;
  int ok;
  initial begin
    a.obj.bias = 3;
    b.obj.bias = 7;
    for (int i = 0; i < 2; i++) begin
      if (i) c.v = b;
      else c.v = a;
      ok = c.randomize() with {
        k == v.obj.add(x);
        d == v.obj.sub(x);
      };
      $display("ok=%0d k=%0d d=%0d", ok, c.k, c.d);
    end
    // CHECK: ok=1 k=5 d=-1
    // CHECK-NEXT: ok=1 k=9 d=-5
  end
endmodule
