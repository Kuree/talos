// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s
// RUN: not %t/native +beyond 2>&1 | FileCheck %s --check-prefix=BEYOND

// A constraint that reads a variable through a rand handle of its own class
// means the variable of the object at the handle, also if that is the object
// itself (IEEE 1800-2023 18.4, 18.5.8).
module top;
  class Node;
    rand bit [3:0] v;
    rand Node k;
    constraint c { k != null -> k.v > 7; }
  endclass
  class Pair;
    rand bit [3:0] v;
    rand Pair k[2];
    constraint c {
      foreach (k[i]) if (k[i] != null) k[i].v == v;
      v > 7;
    }
  endclass
  class Deep;
    rand bit [3:0] v;
    rand Deep k;
    constraint c { if (k != null && k.k != null) k.k.v == 11; }
  endclass
  // The handle comes before the variables it names.
  class First;
    rand First k;
    rand bit [3:0] v;
    rand bit [3:0] q[];
    rand bit [3:0] a[3];
    constraint c {
      q.size() < 6;
      k != null -> k.v > 7 && k.q.size() == 3 && k.a[1] == 9;
    }
  endclass
  typedef class Child;
  class Parent;
    rand Child child;
    rand bit [3:0] w;
  endclass
  class Child;
    rand Parent parent;
    rand bit [3:0] v;
    constraint c { v == parent.w; }
  endclass
  class Other;
    rand bit [3:0] v;
    rand Node n;
    constraint c { n.k.v != 15; n.k.v == v; }
  endclass
  Node a = new, b = new, c = new;
  Pair p = new;
  Deep d = new, e = new;
  Other o = new;
  First f = new;
  Parent parent = new;
  Child child = new;
  int held;
  initial begin
    a.k = a;
    // CHECK: self 1 1
    $write("self %0d ", a.randomize());
    $display("%0d", a.v > 7);
    // CHECK-NEXT: self with 1 12
    $write("self with %0d ", a.randomize() with { v == 12; });
    $display("%0d", a.v);
    // CHECK-NEXT: self below 0 12
    $write("self below %0d ", a.randomize() with { v == 5; });
    $display("%0d", a.v);
    b.k = b;
    a.k = b;
    // CHECK-NEXT: next self 1 1
    $write("next self %0d ", a.randomize());
    $display("%0d", b.v > 7);
    // CHECK-NEXT: next self below 0
    $display("next self below %0d", a.randomize() with { k.k.v == 5; });
    // The object at a handle that is not active is a state object.
    b.k.rand_mode(0);
    b.k = c;
    c.v = 6;
    // CHECK-NEXT: inactive 0 6
    $write("inactive %0d ", a.randomize());
    $display("%0d", c.v);
    c.v = 9;
    // CHECK-NEXT: inactive 1 9
    $write("inactive %0d ", a.randomize());
    $display("%0d", c.v);
    // CHECK-NEXT: inactive self 1 1
    b.k = b;
    b.v = 0;
    $write("inactive self %0d ", a.randomize());
    $display("%0d", b.v > 7);
    p.k[1] = p;
    // CHECK-NEXT: element 1 1
    $write("element %0d ", p.randomize());
    $display("%0d", p.v > 7);
    d.k = d;
    // CHECK-NEXT: deep 1 11
    $write("deep %0d ", d.randomize());
    $display("%0d", d.v);
    d.k = e;
    // CHECK-NEXT: deep null 1
    $display("deep null %0d", d.randomize());
    o.n = c;
    c.k = c;
    // CHECK-NEXT: contained 1 1 1
    $write("contained %0d ", o.randomize());
    $display("%0d %0d", o.v == c.v, c.v inside {[8:14]});
    f.k = f;
    repeat (20)
      held += f.randomize() && f.v > 7 && f.q.size() == 3 && f.a[1] == 9;
    // CHECK-NEXT: handle first 20
    $display("handle first %0d", held);
    f.k.rand_mode(0);
    held = 0;
    repeat (20) held += f.randomize() && f.v > 7 && f.q.size() == 3;
    // CHECK-NEXT: inactive handle first 20
    $display("inactive handle first %0d", held);
    parent.child = child;
    child.parent = parent;
    held = 0;
    repeat (20) held += parent.randomize() && child.v == parent.w;
    repeat (20) held += child.randomize() && child.v == parent.w;
    // CHECK-NEXT: parent 40
    $display("parent %0d", held);
    if ($test$plusargs("beyond")) begin
      // The plan has no variables for a second object below this one.
      e.k = d;
      d.k.k.rand_mode(0);
      // BEYOND: randomize encountered a distinct object beyond the static recursive graph plan
      void'(d.randomize());
      // BEYOND-NOT: reached
      $display("reached");
    end
  end
endmodule
