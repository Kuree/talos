// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s
// REQUIRES: compiled-sampler

// A soft constraint in a foreach over a state array is one of its own for each
// iteration, and later iterations have the higher priority (IEEE 1800-2023
// 18.5.13.1). In one iteration the later constraint does.
module top;
  class Holder;
    int v[$];
  endclass
  class Last;
    rand bit [7:0] y;
    int q[$] = '{3, 9, 300, 7, 400};
    constraint c { foreach (q[i]) soft y == q[i]; }
  endclass
  class Derived extends Last;
    constraint d { soft y == 77; }
  endclass
  class Body;
    rand bit [7:0] y;
    int q[$] = '{5, 6};
    constraint c {
      foreach (q[i]) { soft y == q[i]; soft y == q[i] + 100; y != i; }
    }
  endclass
  // A state guard excludes an iteration, and a random one is part of it.
  class Guards;
    rand bit [7:0] y;
    rand bit g;
    bit on = 1;
    int q[$] = '{4, 5, 6}, skip = 2;
    constraint c { on -> foreach (q[i]) if (i != skip) { g -> soft y == q[i]; } }
  endclass
  class Nested;
    rand bit [7:0] y;
    int q[$] = '{1, 2}, r[$] = '{3, 4};
    constraint c {
      foreach (q[i]) { foreach (r[j]) soft y == q[i] * 10 + r[j]; soft y == q[i]; }
    }
  endclass
  class Around;
    rand bit [7:0] y;
    int q[$] = '{8, 9};
    constraint c { soft y == 1; foreach (q[i]) soft y == q[i]; y > 0; }
  endclass
  class Disable;
    rand bit [7:0] a[4];
    rand bit [7:0] y;
    int q[$] = '{0, 2, 3}, k = 2;
    constraint c {
      foreach (q[i]) { soft a[q[i]] == 5 + i; soft y == 100 + i; }
      disable soft a[k];
      disable soft y;
    }
  endclass
  class Error;
    rand bit [7:0] y;
    Holder h[$];
    constraint c { foreach (h[i]) soft y == h[i].v[0]; }
  endclass
  class Most;
    rand bit [3:0] y;
    int q[$];
    constraint c { foreach (q[i]) soft y != q[i]; }
  endclass

  Last last = new;
  Derived derived = new;
  Body body = new;
  Guards guards = new;
  Nested nested = new;
  Around around = new;
  Disable disabled = new;
  Error error = new;
  Most most = new;
  Holder holder = new;
  bit [255:0] seen;
  int ok, wrong;
  initial begin
    ok = last.randomize();
    // CHECK: last 1 7
    $display("last %0d %0d", ok, last.y);
    ok = last.randomize() with { y < 7; };
    // CHECK: hard 1 3
    $display("hard %0d %0d", ok, last.y);
    ok = last.randomize() with { foreach (q[i]) soft y == q[i] + 20; };
    // CHECK: inline 1 27
    $display("inline %0d %0d", ok, last.y);
    ok = derived.randomize();
    // CHECK: derived 1 77
    $display("derived %0d %0d", ok, derived.y);
    derived.d.constraint_mode(0);
    ok = derived.randomize();
    // CHECK: mode 1 7
    $display("mode %0d %0d", ok, derived.y);
    derived.c.constraint_mode(0);
    repeat (200) begin
      void'(derived.randomize());
      seen[derived.y] = 1;
    end
    // CHECK: off 1
    $display("off %0d", $countones(seen) > 60);

    ok = body.randomize();
    // CHECK: body 1 106
    $display("body %0d %0d", ok, body.y);
    ok = body.randomize() with { y != 106; };
    // CHECK: body 1 6
    $display("body %0d %0d", ok, body.y);
    ok = body.randomize() with { !(y inside {6, 106}); };
    // CHECK: body 1 105
    $display("body %0d %0d", ok, body.y);

    ok = guards.randomize() with { g; };
    // CHECK: guards 1 5
    $display("guards %0d %0d", ok, guards.y);
    guards.on = 0;
    seen = 0;
    repeat (200) begin
      void'(guards.randomize() with { g; });
      seen[guards.y] = 1;
    end
    // CHECK: guards 1
    $display("guards %0d", $countones(seen) > 60);

    ok = nested.randomize();
    // CHECK: nested 1 2
    $display("nested %0d %0d", ok, nested.y);
    ok = nested.randomize() with { y != 2; };
    // CHECK: nested 1 24
    $display("nested %0d %0d", ok, nested.y);
    ok = nested.randomize() with { !(y inside {2, 23, 24}); };
    // CHECK: nested 1 1
    $display("nested %0d %0d", ok, nested.y);
    ok = nested.randomize() with { !(y inside {1, 2, 23, 24}); };
    // CHECK: nested 1 14
    $display("nested %0d %0d", ok, nested.y);

    ok = around.randomize();
    // CHECK: around 1 9
    $display("around %0d %0d", ok, around.y);
    ok = around.randomize() with { y < 8; };
    // CHECK: around 1 1
    $display("around %0d %0d", ok, around.y);

    // Only the iterations whose element is the disabled one are discarded.
    seen = 0;
    repeat (200) begin
      wrong += !disabled.randomize();
      wrong += disabled.a[0] != 5 || disabled.a[3] != 7;
      seen[disabled.a[2]] = 1;
    end
    // CHECK: disabled 1
    $display("disabled %0d", $countones(seen) > 60);

    holder.v = '{6};
    error.h.push_back(holder);
    ok = error.randomize();
    // CHECK: error 1 6
    $display("error %0d %0d", ok, error.y);
    error.h.push_front(null);
    ok = error.randomize();
    // CHECK: error 0
    $display("error %0d", ok);

    // The two that no other one excludes, equally often, and at last the first.
    for (int x = 0; x < 14; x++) most.q.push_back(x);
    seen = 0;
    repeat (100) begin
      wrong += !most.randomize();
      seen[most.y] = 1;
    end
    // CHECK: most c000
    $display("most %0h", seen);
    most.q.push_back(14);
    most.q.push_back(15);
    ok = most.randomize();
    // CHECK: most 1 0
    $display("most %0d %0d", ok, most.y);

    last.q = {};
    for (int x = 0; x < 20000; x++) last.q.push_back(x);
    ok = last.randomize();
    // CHECK: many 1 255
    $display("many %0d %0d", ok, last.y);
    // CHECK: wrong 0
    $display("wrong %0d", wrong);
  end
endmodule
