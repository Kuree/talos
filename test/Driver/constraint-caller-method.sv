// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O0 %s -o %t/o0
// RUN: %t/o0 | FileCheck %s
// RUN: talos --execution-tier=native -O3 %s -o %t/o3
// RUN: %t/o3 | FileCheck %s

// A name in an inline constraint that the class of the randomized object does
// not declare, or that local:: qualifies, belongs to the scope of the call, so
// a method is one of the object that calls randomize() (IEEE 1800-2023 18.7,
// 18.7.1, 18.12).
module top;
  class Item;
    rand int y;
    int k = 9;
    function int both(); return k; endfunction
  endclass
  class Driver;
    int k = 3;
    Item item = new;
    function int both(); return k; endfunction
    virtual function int scaled(int a); return a + k; endfunction
    static function int next(int a); return a + 1; endfunction
    function void go();
      int x, z, ok;
      ok = item.randomize() with { y == local::both(); };
      $display("local %0d %0d", ok, item.y);
      ok = item.randomize() with { y == both(); };
      $display("item %0d %0d", ok, item.y);
      ok = item.randomize() with { y == scaled(10); };
      $display("virtual %0d %0d", ok, item.y);
      ok = item.randomize() with { y == local::next(local::k); };
      $display("static %0d %0d", ok, item.y);
      ok = std::randomize(x, z) with { z == 4; x == scaled(z) + both(); };
      $display("std %0d %0d", ok, x);
    endfunction
  endclass
  class Special extends Driver;
    virtual function int scaled(int a); return a * k; endfunction
  endclass
  Driver driver = new;
  Special special = new;
  initial begin
    // CHECK: local 1 3
    // CHECK-NEXT: item 1 9
    // CHECK-NEXT: virtual 1 13
    // CHECK-NEXT: static 1 4
    // CHECK-NEXT: std 1 10
    driver.go();
    driver = special;
    // CHECK-NEXT: local 1 3
    // CHECK-NEXT: item 1 9
    // CHECK-NEXT: virtual 1 30
    // CHECK-NEXT: static 1 4
    // CHECK-NEXT: std 1 15
    driver.go();
  end
endmodule
