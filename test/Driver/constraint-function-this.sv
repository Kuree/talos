// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// In a function that a constraint calls, `this` is the object that randomize()
// was called on, not that of the method that makes the call (IEEE 1800-2023
// 8.11, 18.5.11).
module top;
  class Base;
    int id = 70;
    virtual function int plus(int k); return id + k; endfunction
  endclass
  class Item extends Base;
    rand int m, n;
    constraint c { m == self().plus(2); n == number(self()); }
    function Base self(); return this; endfunction
    function int number(Base object);
      return object == null ? -1 : object.id;
    endfunction
    function int other(Item item); return item.randomize(); endfunction
  endclass
  class Driver;
    int id = 5;
    function int go(Item item);
      return item.randomize() with { m > 0; };
    endfunction
  endclass
  int ok;
  initial begin
    static Item first = new, second = new;
    static Driver driver = new;
    ok = first.randomize();
    // CHECK: 1 72 70
    $display("%0d %0d %0d", ok, first.m, first.n);
    first.id = 33;
    ok = driver.go(first);
    // CHECK-NEXT: 1 35 33
    $display("%0d %0d %0d", ok, first.m, first.n);
    first.id = 34;
    ok = second.other(first);
    // CHECK-NEXT: 1 36 34
    $display("%0d %0d %0d", ok, first.m, first.n);
    $finish(0);
  end
endmodule
