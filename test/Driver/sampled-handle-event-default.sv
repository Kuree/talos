// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// 16.5.1. Both null and non-null declarations matter. A trigger in
// the first step counts only for the next tick, even inside a function.
class C;
  int x = 9;
endclass
interface I;
endinterface
module top;
  C h, other = new;
  I a();
  virtual I v;
  event e;
  bit c;
  function automatic int f();
    if (h == null) return 42;
    return h.x;
  endfunction
  function automatic bit fired(); return e.triggered; endfunction
  always @(posedge c)
    $display("%b %b %b %0d %b", $past(h == null), $past(other == null),
             $past(v == null), $past(f()), $past(fired()));
  initial begin
    h = other; other = null; v = a;
    #1 ->e; c = 1;
    #1 c = 0;
    #1 c = 1;
  end
endmodule

// CHECK: 1 0 1 42 0
// CHECK-NEXT: 0 1 0 9 1
