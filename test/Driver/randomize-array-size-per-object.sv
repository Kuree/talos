// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 18.4: the size of a random dynamic array that no constraint
// restricts stays the same. A constraint on the array of one object says nothing
// about that of another object of the same class, and each object has its own
// constraint_mode().
// CHECK-NOT: bad
// CHECK: E 1 3 4
// CHECK-NEXT: G 1 5 2 7
// CHECK-NEXT: H 1 6 3
// CHECK-NEXT: Q 1 7 2
// CHECK-NOT: bad
// CHECK: end
class Bounded;
  rand int data[];
  constraint own { data.size() inside {[0:20]}; }
  function new(int n); data = new[n]; endfunction
endclass
class Plain;
  rand int data[];
  function new(int n); data = new[n]; endfunction
endclass
class D;
  rand Plain b, o;
  constraint c { b.data.size() < 9; }
  function new(); b = new(6); o = new(6); endfunction
endclass
class E;
  rand Plain b, o;
  constraint c { b.data.size() == 3; }
  function new(); b = new(6); o = new(4); endfunction
endclass
class F;
  rand Bounded x, y;
  function new(); x = new(2); y = new(2); endfunction
endclass
class G;
  rand Plain arr[3];
  constraint c { arr[1].data.size() == 2; }
  function new(); foreach (arr[i]) arr[i] = new(5 + i); endfunction
endclass
class H;
  rand Plain b, o;
  function new(); b = new(6); o = new(4); endfunction
endclass
class Q;
  rand Plain in;
  rand int data[];
  constraint c { data.size() == 2; }
  function new(); in = new(7); data = new[5]; endfunction
endclass
module top;
  D d; E e; F f; G g; H h; Q q;
  int r;
  initial begin
    d = new;
    repeat (20) begin
      r = d.randomize();
      if (r != 1 || d.b.data.size() > 8 || d.o.data.size() != 6) $display("D bad");
    end
    e = new; r = e.randomize();
    $display("E %0d %0d %0d", r, e.b.data.size(), e.o.data.size());
    f = new; f.x.own.constraint_mode(0);
    repeat (5) begin
      r = f.randomize();
      if (r != 1 || f.x.data.size() != 2 || f.y.data.size() > 20) $display("F bad");
    end
    f = new; f.y.own.constraint_mode(0);
    repeat (5) begin
      r = f.randomize();
      if (r != 1 || f.y.data.size() != 2 || f.x.data.size() > 20) $display("F bad");
    end
    g = new; r = g.randomize();
    $display("G %0d %0d %0d %0d", r, g.arr[0].data.size(), g.arr[1].data.size(), g.arr[2].data.size());
    h = new; r = h.randomize() with { o.data.size() == 3; };
    $display("H %0d %0d %0d", r, h.b.data.size(), h.o.data.size());
    q = new; r = q.randomize();
    $display("Q %0d %0d %0d", r, q.in.data.size(), q.data.size());
    $display("end");
  end
endmodule
