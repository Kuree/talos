// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s
// REQUIRES: compiled-sampler

// A foreach constraint over a queue or dynamic array that randomize() does not
// change is solved with the other constraints, so randomize() returns 1 when a
// solution exists, however few of the values are legal (IEEE 1800-2023
// 18.5.7.1, 18.6.1).
module top;
  class Bound;
    rand int y;
    int q[$] = '{3, 5};
    constraint c { foreach (q[i]) y > q[i]; y < 8; }
  endclass
  class Branch;
    rand int y;
    bit b;
    int q[$] = '{3, 5};
    constraint c { if (b) { foreach (q[i]) y > q[i]; y < 7; } else y == 9; }
  endclass
  // A state guard excludes an element, and a random one applies to each.
  class Guards;
    rand int y, z;
    integer q[] = '{4, 'x, 6};
    bit skip[] = '{0, 1, 0};
    constraint c {
      foreach (q[i]) if (!skip[i]) { z == q[i] -> y == q[i] * 1000; }
      z inside {4, 6};
    }
  endclass
  class Row;
    int v[$];
  endclass
  // One loop inside another, and a null handle in the middle of a queue.
  class Nested;
    rand bit [99:0] y;
    Row rows[$];
    constraint c {
      foreach (rows[i])
        if (rows[i] != null) {
          foreach (rows[i].v[j]) y > rows[i].v[j] + i;
          y < 100'd42;
        }
    }
  endclass
  // Each element of a fixed random array takes its own element of the queue.
  class Copy;
    rand bit signed [15:0] d[4];
    shortint q[$] = '{-300, 7, 0, 32767};
    constraint c { foreach (q[i]) d[i] == q[i]; }
  endclass
  class Order;
    rand bit s;
    rand int y;
    int q[$] = '{3, 5};
    constraint c {
      solve s before y;
      foreach (q[i]) s -> y > q[i];
      s -> y < 7;
      soft y < 100;
    }
  endclass
  // The solver does not take membership in a queue inside a loop yet. All
  // values of such a small variable are tried instead.
  class Members;
    rand bit [3:0] y;
    int q[$] = '{3, 5}, r[$] = '{4, 9};
    constraint c { foreach (q[i]) y inside {r, q[i]}; }
  endclass
  // A condition on the index picks one element for a signed variable.
  class Pick;
    rand int x;
    Row h;
    constraint c {
      x inside {[-20:20]};
      foreach (h.v[i]) if (i == 0) x == h.v[i];
    }
  endclass
  // The guard of a loop over a null handle has an else branch.
  class Else;
    rand int x;
    Row h;
    constraint c {
      if (h != null) { foreach (h.v[i]) x > h.v[i]; x < 17; } else x == 3;
    }
  endclass
  // A real value and a function of an element are state too.
  class Computed;
    rand int x;
    real r[$] = '{3.4, 5.5};
    function automatic int twice(int v); return 2 * v; endfunction
    constraint c { foreach (r[i]) x > twice(int'(r[i])); x < 14; }
  endclass
  Bound bound = new;
  Branch branch = new;
  Guards guards = new;
  Nested nested = new;
  Copy copy = new;
  Order order = new;
  Members members = new;
  Pick pick = new;
  Else other = new;
  Computed computed = new;
  int local_q[] = '{70, 80}, y, count[2], ones;
  bit good;
  initial begin
    good = 1;
    repeat (400) begin
      good &= bound.randomize() == 1 && bound.y inside {6, 7};
      count[bound.y - 6]++;
    end
    // Both values are equally likely (18.5.9).
    // CHECK: bound 1 1
    $display("bound %0d %0d", good, count[0] > 140 && count[1] > 140);
    // CHECK-NEXT: branch 1 9 1 6
    $write("branch %0d %0d ", branch.randomize(), branch.y);
    branch.b = 1;
    $display("%0d %0d", branch.randomize(), branch.y);
    // CHECK-NEXT: empty 1 1
    bound.q.delete();
    $display("empty %0d %0d", bound.randomize(), bound.y < 8);
    // CHECK-NEXT: guards 1
    good = 1;
    repeat (20)
      good &= guards.randomize() == 1 && guards.y == guards.z * 1000;
    $display("guards %0d", good);
    // CHECK-NEXT: nested 1 41 0
    nested.rows = '{null, null, null};
    nested.rows[0] = new;
    nested.rows[2] = new;
    nested.rows[2].v = '{1, 38};
    $write("nested %0d %0d ", nested.randomize(), nested.y);
    nested.rows[0].v = '{41};
    $display("%0d", nested.randomize());
    // CHECK-NEXT: copy 1 -300 7 0 32767
    $display("copy %0d %0d %0d %0d %0d", copy.randomize(), copy.d[0], copy.d[1],
             copy.d[2], copy.d[3]);
    // CHECK-NEXT: order 1 1
    good = 1;
    repeat (400) begin
      good &= order.randomize() == 1 && order.y < 100 &&
              (!order.s || order.y == 6);
      ones += order.s;
    end
    $display("order %0d %0d", good, ones > 140 && ones < 260);
    // CHECK-NEXT: scope 1 1
    $write("scope %0d ", std::randomize(y) with {
      foreach (local_q[i]) y > local_q[i];
      y < 83;
    });
    $display("%0d", y inside {81, 82});
    // CHECK-NEXT: members 1 1
    $write("members %0d ", members.randomize());
    $display("%0d", members.y inside {4, 9});
    // CHECK-NEXT: pick 1 -7
    pick.h = new;
    pick.h.v = '{-7, 15};
    $display("pick %0d %0d", pick.randomize(), pick.x);
    // CHECK-NEXT: else 1 3 1 16
    $write("else %0d %0d ", other.randomize(), other.x);
    other.h = pick.h;
    $display("%0d %0d", other.randomize(), other.x);
    // CHECK-NEXT: computed 1 13
    $display("computed %0d %0d", computed.randomize(), computed.x);
  end
endmodule
