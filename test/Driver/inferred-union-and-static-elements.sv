// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s


// always_comb waits for changes of an array in a tagged union (IEEE 1800-2023
// 11.9). A static property is a variable of its own, so a read through a handle
// waits for the element that it names and not for the handle (8.9, 11.5.3). A
// block and a function that it calls wait for the same.

module top;
  typedef union tagged { int q[$]; int n; } union_t;
  class C;
    static int m[string];
  endclass

  union_t u = tagged q '{1, 2};
  C h;
  int own, called, held;
  int runs[4];

  function automatic int first();
    return u.q[0];
  endfunction
  function automatic int property_();
    return h.m["a"];
  endfunction

  always_comb begin own = u.q[0]; runs[0]++; end
  always_comb begin called = first(); runs[1]++; end
  always_comb begin held = h.m["a"]; runs[2]++; end
  always_comb begin void'(property_()); runs[3]++; end

  initial begin
    // CHECK: start 1 1 '{1, 1, 1, 1}
    #1 $display("start %0d %0d %p", own, called, runs);
    u.q[0] = 5;
    h = new;
    C::m["b"] = 1;
    // CHECK-NEXT: union 5 5 '{2, 2, 1, 1}
    #1 $display("union %0d %0d %p", own, called, runs);
    C::m["a"] = 1;
    // CHECK-NEXT: static 5 5 '{2, 2, 2, 2}
    #1 $display("static %0d %0d %p", own, called, runs);
  end
endmodule
