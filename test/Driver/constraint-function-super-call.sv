// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// A constraint may call a virtual method whose body calls the method that it
// overrides, which super selects whatever the object is (IEEE 1800-2023 8.15,
// 18.5.11).
module top;
  class A;
    int b = 3;
    virtual function int f(); return b; endfunction
  endclass
  class X extends A;
    virtual function int f(); return super.f() + 1; endfunction
  endclass
  class Z extends X;
    virtual function int f(); int t; t = super.f(); return t * 2; endfunction
  endclass
  class Outside;
    A a;
    rand int x;
    constraint c { x == a.f(); }
  endclass
  class Inside extends X;
    rand int x;
    constraint c { x == super.f() + f(); }
    virtual function int f(); return super.f() + 100; endfunction
  endclass
  int ok;
  initial begin
    static Outside outside = new;
    static Inside inside_ = new;
    static A a = new;
    static X x = new;
    static Z z = new;
    x.b = 10;
    z.b = 20;
    // CHECK: 1 3
    outside.a = a;
    ok = outside.randomize();
    $display("%0d %0d", ok, outside.x);
    // CHECK-NEXT: 1 11
    outside.a = x;
    ok = outside.randomize();
    $display("%0d %0d", ok, outside.x);
    // CHECK-NEXT: 1 42
    outside.a = z;
    ok = outside.randomize();
    $display("%0d %0d", ok, outside.x);
    // CHECK-NEXT: 1 108
    ok = inside_.randomize();
    $display("%0d %0d", ok, inside_.x);
    $finish(0);
  end
endmodule
