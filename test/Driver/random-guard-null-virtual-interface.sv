// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// A constraint guard also protects a read through a virtual interface that is
// null: the part of the constraint that it leaves out reads nothing (IEEE
// 1800-2023 18.5.12, 25.9).
interface ifc;
  int x;
endinterface
module top;
  ifc i0(), i1();
  class A;
    virtual ifc b;
    rand int k;
    constraint c { k inside {[0:100]}; if (b != null) k == b.x; else k == 7; }
  endclass
  class B;
    virtual ifc b;
    rand int k;
    constraint c { k inside {[0:100]}; (b == null) || (k == b.x); }
  endclass
  A a = new;
  B b = new;
  int ok;
  initial begin
    i0.x = 11;
    i1.x = 22;
    ok = a.randomize();
    // CHECK: a 1 7
    $display("a %0d %0d", ok, a.k);
    a.b = i0;
    ok = a.randomize();
    // CHECK-NEXT: a 1 11
    $display("a %0d %0d", ok, a.k);
    ok = b.randomize();
    // CHECK-NEXT: b 1
    $display("b %0d", ok);
    b.b = i1;
    ok = b.randomize();
    // CHECK-NEXT: b 1 22
    $display("b %0d %0d", ok, b.k);
    $finish(0);
  end
endmodule
