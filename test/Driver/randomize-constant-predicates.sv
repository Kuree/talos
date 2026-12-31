// REQUIRES: z3
// RUN: talos -O0 %s -o %t 2>&1 | FileCheck %s --implicit-check-not='cannot all hold'
// RUN: %t | FileCheck %s --check-prefix=OUT
// RUN: talos -O3 --execution-tier=bytecode %s -o %t 2>&1 | FileCheck %s --implicit-check-not='cannot all hold'
// RUN: %t | FileCheck %s --check-prefix=OUT

// IEEE 1800-2023 18.6.1, 18.9. State comparisons share one input.
// A false predicate of a disabled block has no effect.
module top;
  class Empty;
    int v;
    constraint c { v == 1; v == 2; }
  endclass
  class FalseBlock;
    rand int x;
    constraint c { 0; }
  endclass
  class Switch;
    rand bit b;
    constraint c { 1 == 2; }
  endclass
  Empty e = new;
  FalseBlock f = new;
  Switch s = new;
  initial begin
    // CHECK: :[[@LINE+1]]:{{[0-9]+}}: warning: these constraints cannot all hold
    $display("state %0d", e.randomize());
    // CHECK: :[[@LINE+1]]:{{[0-9]+}}: warning: these constraints cannot all hold
    $display("check %0d", e.randomize(null));
    // CHECK: :[[@LINE+1]]:{{[0-9]+}}: warning: these constraints cannot all hold
    $display("class %0d", f.randomize());
    // CHECK: :[[@LINE+1]]:{{[0-9]+}}: warning: these constraints cannot all hold
    $display("scope %0d", std::randomize() with { 1 == 2; });
    $display("true %0d", std::randomize() with { 1 == 1; });
    $display("on %0d", s.randomize());
    s.c.constraint_mode(0);
    $display("off %0d", s.randomize());
  end
endmodule
// OUT: state 0
// OUT-NEXT: check 0
// OUT-NEXT: class 0
// OUT-NEXT: scope 0
// OUT-NEXT: true 1
// OUT-NEXT: on 0
// OUT-NEXT: off 1
