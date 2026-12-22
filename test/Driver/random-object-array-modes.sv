// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// rand_mode of an array of rand handles or of a variable of one element,
// constraint_mode of one element, soft constraints of the elements, which have
// a higher priority in later elements and a lower one than in the containing
// object, and randomize(null) (IEEE 1800-2023 18.5.13.1, 18.8, 18.9, 18.11.1).
module top;
  class Item;
    rand bit [3:0] v;
    int id;
    constraint k { v > 2; }
    constraint s { soft v == id; }
    function new(int id); this.id = id; endfunction
  endclass
  class Holder;
    rand Item m[3];
    function new; foreach (m[i]) m[i] = new(i + 5); endfunction
    function void show(int result);
      $display("%0d: %0d %0d %0d", result, m[0].v, m[1].v, m[2].v);
    endfunction
  endclass
  class Preferred extends Holder;
    constraint c { soft m[0].v == 9; }
  endclass
  Holder h = new;
  Preferred p = new;
  initial begin
    // CHECK: 1: 5 6 7
    h.show(h.randomize());
    // CHECK-NEXT: 1: 7 7 7
    h.show(h.randomize() with { m[0].v == m[1].v; m[1].v == m[2].v; });
    // CHECK-NEXT: 1: 9 6 7
    p.show(p.randomize());
    h.m[1].v = 11;
    h.m[1].v.rand_mode(0);
    // CHECK-NEXT: 1: 11 11 7
    h.show(h.randomize() with { m[0].v == m[1].v; });
    h.m[1].v = 1;
    // Element 1 violates its constraint, and no element changes.
    // CHECK-NEXT: 0: 11 1 7
    h.show(h.randomize());
    h.m[1].k.constraint_mode(0);
    // CHECK-NEXT: 1: 5 1 7
    h.show(h.randomize());
    h.m[1].v.rand_mode(1);
    h.m.rand_mode(0);
    foreach (h.m[i]) h.m[i].v = i;
    // CHECK-NEXT: 1: 0 1 2
    h.show(h.randomize());
    h.m.rand_mode(1);
    // CHECK-NEXT: 0: 0 1 2
    h.show(h.randomize(null));
    foreach (h.m[i]) h.m[i].v = 3 * i + 3;
    // CHECK-NEXT: 1: 3 6 9
    h.show(h.randomize(null));
  end
endmodule
