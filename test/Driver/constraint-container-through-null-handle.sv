// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// A constraint that tests for membership of a queue, loops over a dynamic array
// or reduces one with a with clause, through a null handle, makes randomize()
// return 0, unless a guard excludes it. So does a with clause that reads through
// one (IEEE 1800-2023 18.5.12, 18.6.3).
module top;
  class Holder;
    int list[$] = '{3, 5};
    bit [3:0] dyn[] = '{4, 6};
    int one = 1;
  endclass
  class Member;
    rand int y;
    Holder h;
    constraint c { y inside {h.list}; }
  endclass
  class Loop;
    rand bit [3:0] y;
    Holder h;
    constraint c { foreach (h.dyn[i]) y > h.dyn[i]; }
  endclass
  class Sum;
    rand int y;
    Holder h;
    constraint c { y == h.list.sum() with (item * 2); }
  endclass
  class Guarded;
    rand int x;
    rand bit [3:0] z;
    Holder h;
    constraint c {
      h != null -> x inside {h.list};
      h == null -> x == 9;
      if (h != null) z == h.list.sum() with (item + 1); else z == 1;
    }
  endclass
  class GuardedLoop;
    rand bit [3:0] y;
    Holder h;
    constraint c {
      if (h != null) { foreach (h.dyn[i]) y > h.dyn[i]; } else y == 2;
    }
  endclass
  class Clause;
    rand int x;
    Holder h = new, n;
    constraint c { x == h.list.sum() with (item + n.one); }
  endclass
  class GuardedClause;
    rand int x, y;
    Holder h = new, n;
    constraint c {
      n != null -> x == h.list.sum() with (item + n.one);
      n == null -> x == 7;
      y == h.list.sum() with (n != null ? n.one : item);
    }
  endclass
  class ClauseIndex;
    rand int x;
    int values[] = '{10, 11, 12, 13, 14, 15};
    Holder h = new;
    constraint c { x == h.list.sum() with (values[item]); }
  endclass
  Clause cl = new;
  GuardedClause gc = new;
  ClauseIndex ci = new;
  Holder h = new;
  Member m = new;
  Loop l = new;
  Sum s = new;
  Guarded g = new;
  GuardedLoop gl = new;
  initial begin
    // CHECK: 0 0 0
    $write("%0d ", m.randomize());
    $write("%0d ", l.randomize());
    $display("%0d", s.randomize());
    // CHECK-NEXT: 1 9 1
    $write("%0d ", g.randomize());
    $display("%0d %0d", g.x, g.z);
    // CHECK-NEXT: 1 2
    $write("%0d ", gl.randomize());
    $display("%0d", gl.y);
    // CHECK-NEXT: 0 1 7 8 1 28
    $write("%0d ", cl.randomize());
    $write("%0d ", gc.randomize());
    $write("%0d %0d ", gc.x, gc.y);
    $write("%0d ", ci.randomize());
    $display("%0d", ci.x);
    cl.n = h;
    gc.n = h;
    ci.values = new[4](ci.values);
    // CHECK-NEXT: 1 10 1 10 2 0
    $write("%0d ", cl.randomize());
    $write("%0d ", cl.x);
    $write("%0d ", gc.randomize());
    $write("%0d %0d ", gc.x, gc.y);
    $display("%0d", ci.randomize());
    m.h = h;
    l.h = h;
    s.h = h;
    g.h = h;
    gl.h = h;
    // CHECK-NEXT: 1 1
    $write("%0d ", m.randomize());
    $display("%0d", m.y inside {3, 5});
    // CHECK-NEXT: 1 1
    $write("%0d ", l.randomize());
    $display("%0d", l.y > 6);
    // CHECK-NEXT: 1 16
    $write("%0d ", s.randomize());
    $display("%0d", s.y);
    // CHECK-NEXT: 1 1 10
    $write("%0d ", g.randomize());
    $display("%0d %0d", g.x inside {3, 5}, g.z);
    // CHECK-NEXT: 1 1
    $write("%0d ", gl.randomize());
    $display("%0d", gl.y > 6);
  end
endmodule
