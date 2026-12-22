// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s
// REQUIRES: compiled-sampler

// The loop variable of a foreach in a constraint is a variable of its own, also
// when an earlier loop of the block has one of the same name (IEEE 1800-2023
// 6.21, 18.5.7.1).
module top;
  class C;
    rand int y;
    int q[$] = '{3, 5};
    constraint c { y < 8; }
  endclass
  C c = new;
  int l[$];
  initial begin
    int ok;
    for (int i = 0; i < 5; i++) l.push_back(i);
    ok = c.randomize() with { foreach (q[i]) y > q[i] + i; };
    // CHECK: ok 1 y 7
    $display("ok %0d y %0d", ok, c.y);
    foreach (l[i]) l[i] += i;
    ok = c.randomize() with { foreach (q[i]) y == 2 + i + (1 - i); };
    // CHECK: ok 1 y 3 sum 20
    $display("ok %0d y %0d sum %0d", ok, c.y, l.sum());
  end
endmodule
