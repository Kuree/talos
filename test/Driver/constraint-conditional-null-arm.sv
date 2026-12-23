// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// A conditional operator in a constraint may select null as a handle
// (IEEE 1800-2023 11.4.11, 18.5.12).
module top;
  class Holder;
    int v = 11;
  endclass
  class C;
    Holder h;
    bit pick;
    rand bit [3:0] x;
    function new();
      h = new;
    endfunction
    constraint k {
      x == ((pick ? h : null) == null ? 1 : 2);
    }
  endclass
  class Member;
    Holder h;
    bit pick;
    rand bit [3:0] x;
    function new();
      h = new;
    endfunction
    constraint k { x == (pick ? null : h).v; }
  endclass
  initial begin
    automatic C c = new;
    automatic Member m = new;
    int passed;
    for (int i = 0; i < 2; i++) begin
      c.pick = i[0];
      m.pick = i[0];
      passed = c.randomize();
      $display("null arm %0d: %0d %0d", i, passed, c.x);
      passed = m.randomize();
      $display("member %0d: %0d %0d", i, passed, passed ? m.x : 0);
    end
  end
endmodule

// CHECK: null arm 0: 1 1
// CHECK-NEXT: member 0: 1 11
// CHECK-NEXT: null arm 1: 1 2
// CHECK-NEXT: member 1: 0 0
