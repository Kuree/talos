// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// A constraint may call a function through a handle of an interface class
// (IEEE 1800-2023 8.26, 18.5.11); the object's class selects the method, which
// it declares or inherits.
module top;
  interface class Scale;
    pure virtual function int scale(int x);
  endclass
  interface class Both extends Scale;
    pure virtual function int offset(int x);
  endclass
  class Twice implements Scale;
    virtual function int scale(int x); return x * 2; endfunction
  endclass
  class Thrice extends Twice;
    virtual function int scale(int x); return x * 3; endfunction
  endclass
  class Inherits extends Thrice;
  endclass
  class Full implements Both;
    int k = 100;
    virtual function int scale(int x); return x * 4; endfunction
    virtual function int offset(int x); return x + k; endfunction
  endclass
  class Item;
    rand int v, w;
    Scale s;
    Both b;
    constraint c { v == s.scale(21); w == b.offset(1) + b.scale(1); }
  endclass
  initial begin
    automatic Item item = new;
    automatic Twice twice = new;
    automatic Thrice thrice = new;
    automatic Inherits inherits = new;
    automatic Full full = new;
    item.b = full;
    item.s = twice;
    // CHECK: 1 42 105
    $display("%0d %0d %0d", item.randomize(), item.v, item.w);
    item.s = thrice;
    // CHECK-NEXT: 1 63 105
    $display("%0d %0d %0d", item.randomize(), item.v, item.w);
    item.s = inherits;
    full.k = 200;
    // CHECK-NEXT: 1 63 205
    $display("%0d %0d %0d", item.randomize(), item.v, item.w);
    item.s = full;
    // CHECK-NEXT: 1 84 205
    $display("%0d %0d %0d", item.randomize(), item.v, item.w);
  end
endmodule
