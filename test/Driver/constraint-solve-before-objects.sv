// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// solve...before orders the variables of two objects of one class, held by two
// rand handles or by an array of them. A null handle has nothing to order
// (IEEE 1800-2023 18.4, 18.5.9).
module top;
  class Item;
    rand bit [3:0] v;
  endclass
  class Low extends Item;
    constraint l { v < 12; }
  endclass
  class Pair;
    rand Item a, b;
    constraint c {
      solve a.v before b.v;
      if (a != null && b != null) a.v == 3 -> b.v == 4;
    }
  endclass
  class Array;
    rand Item m[2];
    constraint c { solve m[0].v before m[1].v; m[0].v == 3 -> m[1].v == 4; }
  endclass
  Pair p = new;
  Array q = new;
  Low low = new;
  int pairs, elements;
  initial begin
    p.a = new;
    p.b = new;
    foreach (q.m[i]) q.m[i] = new;
    repeat (1600) begin
      void'(p.randomize());
      pairs += p.a.v == 3;
      void'(q.randomize());
      elements += q.m[0].v == 3;
    end
    // One in 16, and one in 241 without the order.
    // CHECK: 1 1
    $display("%0d %0d", pairs inside {[60:140]}, elements inside {[60:140]});
    p.a = null;
    p.b = low;
    // CHECK-NEXT: 1 1
    $write("%0d ", p.randomize());
    $display("%0d", low.v < 12);
  end
endmodule
