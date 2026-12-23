// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 18.5.8: randomize() solves for the random variables of every
// object that rand handles reach. A constraint may name such an object by a
// handle that is not random too, and then means the same variables. Through a
// handle to any other object it reads state variables.
// CHECK-NOT: bad
// CHECK: self 0 0
// CHECK-NEXT: state 1 7 7
// CHECK-NEXT: null 0 0
// CHECK-NEXT: member 1 5
// CHECK-NEXT: single 1 1
// CHECK-NOT: bad
// CHECK: end
typedef struct { rand bit [3:0] h; } fields;
class Item;
  rand bit [3:0] n, v[3];
  rand int data[];
  Item previous;
  constraint follow {
    previous != null -> n == previous.n + 4'd1 && v[1] == previous.v[2];
    data.size() inside {[1:5]};
    previous != null -> data.size() == previous.data.size() + 1;
  }
endclass
class Pair;
  rand Item a, b;
  function new(); a = new; b = new; b.previous = a; endfunction
endclass
class List;
  rand Item items[3];
  function new();
    foreach (items[i]) items[i] = new;
    for (int i = 1; i < 3; i++) items[i].previous = items[i - 1];
  endfunction
endclass
class Node;
  rand bit [3:0] a;
  Node other;
  constraint differ { a != other.a; }
endclass
class Leaf;
  rand bit [3:0] n;
endclass
class Reader;
  rand bit [3:0] a;
  rand Leaf x, y[2];
  Leaf o;
  constraint read { a == o.n; }
  function new(); x = new; foreach (y[i]) y[i] = new; endfunction
endclass
class Fields;
  rand fields s;
  rand bit [3:0] g;
  Fields o;
  constraint read { g == o.s.h; }
endclass
module top;
  Pair p; List l; Node s; Reader u; Fields f; Leaf t;
  int r;
  task check(string name, bit ok);
    if (r != 1 || !ok) $display("%s bad", name);
  endtask
  initial begin
    p = new;
    repeat (10) begin
      r = p.randomize();
      check("pair", p.b.n == 4'(p.a.n + 1) && p.b.v[1] == p.a.v[2] &&
                    p.b.data.size() == p.a.data.size() + 1);
    end
    // A disabled variable, or the variables of a disabled object, keep the value.
    p.a.n.rand_mode(0); p.a.n = 5;
    repeat (3) begin r = p.randomize(); check("variable", p.a.n == 5 && p.b.n == 6); end
    p.a.n.rand_mode(1); p.a.rand_mode(0); p.a.n = 7;
    repeat (3) begin r = p.randomize(); check("handle", p.a.n == 7 && p.b.n == 8); end
    l = new;
    repeat (10) begin
      r = l.randomize();
      check("list", l.items[1].n == 4'(l.items[0].n + 1) &&
                    l.items[2].n == 4'(l.items[1].n + 1));
    end
    s = new; s.other = new;
    repeat (10) begin r = s.randomize(); check("other", s.a != s.other.a); end
    s.other = s; r = s.randomize();
    $display("self %0d %0d", r, s.a != s.other.a);
    u = new; u.o = new; u.o.n = 7; r = u.randomize();
    $display("state %0d %0d %0d", r, u.a, u.o.n);
    u.o = u.y[1];
    repeat (10) begin r = u.randomize(); check("element", u.a == u.y[1].n); end
    // An inline constraint reads through a local handle.
    t = u.x; u.o = u.x;
    repeat (10) begin
      r = u.randomize() with { t.n > 4'd9; };
      check("local", u.a == u.x.n && u.x.n > 9);
    end
    u.x = null; u.o = null; r = u.randomize();
    $display("null %0d %0d", r, u.o != null);
    f = new; f.o = f;
    repeat (10) begin r = f.randomize(); check("member", f.g == f.s.h); end
    f.o = new; f.o.s.h = 5; r = f.randomize();
    $display("member %0d %0d", r, f.g);
    r = l.items[1].randomize();
    $display("single %0d %0d", r, l.items[1].n == 4'(l.items[0].n + 1));
    $display("end");
  end
endmodule
