// RUN: talos -O0 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos -O3 %s -o %t.opt
// RUN: %t.opt | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 9.4.2, 9.4.3, 13.5.2. The reporting copies follow a
// ref passed inside a recursive function and a method. The handle can
// change while the observed values stay the same.
module top;
  class Leaf;
    int v;
    int q[$];
  endclass
  function automatic bit value(const ref int x);
    return x != 0;
  endfunction
  function automatic bit nonempty(const ref int x[$]);
    return x.size() != 0;
  endfunction
  class Parent;
    Leaf child = new;
    function bit ready();
      return nonempty(child.q);
    endfunction
  endclass
  Parent p = new;
  Leaf other = new;
  function automatic bit nested(input int n);
    if (n > 0) return nested(n - 1);
    return value(p.child.v);
  endfunction

  int a, b, c, d;
  initial @(nested(2)) a = $time;
  initial wait (nested(2)) b = $time;
  initial @(p.ready()) c = $time;
  initial wait (p.ready()) d = $time;
  initial begin
    #1 p.child = other;
    #1 other.v = 1;
    #1 other.q.push_back(42);
    #1 $display("field %0d %0d queue %0d %0d", a, b, c, d);
  end
endmodule

// CHECK: field 2 2 queue 3 3
