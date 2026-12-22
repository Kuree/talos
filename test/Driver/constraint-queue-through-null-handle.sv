// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O0 %s -o %t/o0
// RUN: %t/o0 | FileCheck %s
// RUN: talos --execution-tier=native -O3 %s -o %t/o3
// RUN: %t/o3 | FileCheck %s

// A constraint that reads a queue through a null handle makes randomize()
// return 0, unless a guard excludes it (IEEE 1800-2023 18.5.12, 18.6.3).
module top;
  class Holder;
    int list[$] = '{4, 5};
    int dyn[] = '{6};
  endclass
  class Guarded;
    rand int y;
    Holder h;
    constraint c {
      h != null -> y == h.list[1];
      h == null -> y == 1;
    }
  endclass
  class Plain;
    rand int y;
    Holder h;
    constraint c { y == h.dyn[0] + h.list.sum(); }
  endclass
  Guarded g = new;
  Plain p = new;
  int ok;
  initial begin
    ok = g.randomize();
    // CHECK: 1 1
    $display("%0d %0d", ok, g.y);
    g.h = new;
    ok = g.randomize();
    // CHECK-NEXT: 1 5
    $display("%0d %0d", ok, g.y);
    ok = p.randomize();
    // CHECK-NEXT: 0 0
    $display("%0d %0d", ok, p.y);
    p.h = g.h;
    ok = p.randomize();
    // CHECK-NEXT: 1 15
    $display("%0d %0d", ok, p.y);
  end
endmodule
