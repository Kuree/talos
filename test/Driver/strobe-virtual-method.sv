// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// $strobe evaluates its arguments at the end of the time step (IEEE 1800-2023
// 21.2.2), also a virtual method call and one through an interface class, where
// every method that the call may select changes nothing (4.4.2.9).
module top;
  logic [7:0] d = 3;
  wire [7:0] n = d;
  interface class Reads;
    pure virtual function int get(int x);
  endclass
  virtual class Base;
    pure virtual function int f(int x);
  endclass
  class Adds extends Base implements Reads;
    virtual function int f(int x); return x + n; endfunction
    virtual function int get(int x); return f(x) + 100; endfunction
  endclass
  class Doubles extends Adds;
    virtual function int f(int x); return x * d; endfunction
  endclass
  Adds adds = new;
  Doubles doubles = new;
  Base base = adds;
  Reads reads = doubles;
  initial begin
    $strobe("strobe %0d %0d", base.f(2), reads.get(2));
    d = 4;
    // CHECK: strobe 6 108
    #1 base = doubles;
    $strobe("strobe %0d", base.f(2));
    d = 5;
    // CHECK-NEXT: strobe 10
    #1 $finish(0);
  end
endmodule
