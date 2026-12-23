// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 18.11: the variables that the argument list of randomize()
// names are the random ones, and every other variable of the object is a state
// variable. With randomize(next), the constraints on the object at next still
// apply, and read the variables of the first object as they are.
// CHECK: next 1 6 7 3
// CHECK-NEXT: both 1 1
// CHECK-NEXT: value 1 6 7
// CHECK-NEXT: with 1 6 7
// CHECK-NEXT: with 0
// CHECK-NEXT: null 1
// CHECK-NEXT: self 0 6
// CHECK-NEXT: derived 1 6 9 7
// CHECK-NEXT: size 1 4 4
// CHECK-NEXT: size 1 4 4
package p;
  class Base;
    rand bit [3:0] u;
  endclass
  class Node extends Base;
    rand Node next;
    rand bit [3:0] v;
    constraint c { next != null -> next.v == v + 4'd1 && next.u == u; }
  endclass
endpackage
module top;
  class Derived extends p::Base;
    rand Derived other;
    rand bit [3:0] w[2];
    constraint d { other != null -> w[1] == other.u && other.w[0] == w[0]; }
  endclass
  class Box;
    rand int data[];
  endclass
  class Sized;
    rand Box b;
    rand int k;
    constraint c { k == b.data.size(); b.data.size() == 4; }
    function new(); b = new; endfunction
  endclass
  p::Node a, b;
  Derived x, y;
  Sized s;
  int r;
  initial begin
    a = new; b = new; a.next = b; a.v = 6; a.u = 3;
    r = a.randomize(next); $display("next %0d %0d %0d %0d", r, a.v, b.v, b.u);
    r = a.randomize(v, next); $display("both %0d %0d", r, b.v == 4'(a.v + 1));
    b.v = 7; a.u = 5; b.u = 5;
    r = a.randomize(v); $display("value %0d %0d %0d", r, a.v, b.v);
    b.v = 0;
    r = a.randomize(next) with { next.v > v; }; $display("with %0d %0d %0d", r, a.v, b.v);
    r = a.randomize(next) with { next.v == v; }; $display("with %0d", r);
    a.next = null; r = a.randomize(next); $display("null %0d", r);
    a.next = a; r = a.randomize(next); $display("self %0d %0d", r, a.v);
    x = new; y = new; x.other = y; x.u = 6; x.w[0] = 9; x.w[1] = 7;
    r = x.randomize(other); $display("derived %0d %0d %0d %0d", r, x.u, y.w[0], y.u);
    s = new;
    r = s.randomize(k, b); $display("size %0d %0d %0d", r, s.k, s.b.data.size());
    r = s.randomize(b); $display("size %0d %0d %0d", r, s.k, s.b.data.size());
  end
endmodule
