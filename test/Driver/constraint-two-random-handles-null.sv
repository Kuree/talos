// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// A constraint may relate the variables of two rand handles of a class that
// another one extends. A null handle makes randomize() return 0, unless a guard
// excludes the constraint (IEEE 1800-2023 18.5.8, 18.5.12, 18.6.3).
module top;
  class Item;
    rand bit [3:0] v;
  endclass
  class Even extends Item;
    constraint e { v[0] == 0; }
  endclass
  class Pair;
    rand Item a, b;
    constraint c { a.v < b.v; }
  endclass
  class Guarded;
    rand Item a, b;
    constraint c { if (b != null) a.v > b.v; else a.v == 7; }
  endclass
  Pair p = new;
  Guarded g = new;
  Even even = new;
  initial begin
    p.a = new;
    g.a = p.a;
    // CHECK: 0
    $display("%0d", p.randomize());
    // CHECK-NEXT: 1 7
    $write("%0d ", g.randomize());
    $display("%0d", g.a.v);
    p.b = even;
    g.b = even;
    // CHECK-NEXT: 1 1 1
    $write("%0d ", p.randomize());
    $display("%0d %0d", p.a.v < p.b.v, p.b.v[0] == 0);
    // CHECK-NEXT: 1 1 1
    $write("%0d ", g.randomize());
    $display("%0d %0d", g.a.v > g.b.v, g.b.v[0] == 0);
  end
endmodule
