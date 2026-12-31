// REQUIRES: z3
// RUN: talos -O0 %s -o %t 2>&1 | FileCheck %s --check-prefix=WARN --implicit-check-not=warning:
// RUN: %t | FileCheck %s
// RUN: talos -O3 %s -o %t 2>&1 | FileCheck %s --check-prefix=WARN --implicit-check-not=warning:
// RUN: %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t 2>&1 | FileCheck %s --check-prefix=WARN --implicit-check-not=warning:
// RUN: %t | FileCheck %s

// IEEE 1800-2023 18.6.1. State variables have one value during a call, so
// predicates over them can contradict each other. The warning is the same for
// the constraints of a class, inline constraints and std::randomize().
module top;
  typedef enum bit [1:0] {RED, GREEN, BLUE} color_t;
  typedef struct packed {
    bit [3:0] low, high;
  } pair_t;
  class Mode;
    int m = 1;
  endclass
  class C;
    int v = 1;
    rand bit [3:0] x;
    Mode mode = new;
  endclass
  class D extends C;
    constraint k { v == 1; }
  endclass
  C c = new;
  D d = new;
  int v = 1;
  logic [7:0] l = 1;
  logic [129:0] wide = 1;
  color_t color = RED;
  pair_t pair = 8'h11;
  int list[2] = '{1, 1};
  bit x;
  function automatic int get();
    return v;
  endfunction

  initial begin
    // WARN: :[[#@LINE+1]]:{{[0-9]+}}: warning: these constraints cannot all hold
    $display("%0d", std::randomize(x) with { v == 1; v == 2; });
    // WARN: :[[#@LINE+1]]:{{[0-9]+}}: warning: these constraints cannot all hold
    $display("%0d", std::randomize(x) with { l < 4; l > 4; });
    // WARN: :[[#@LINE+1]]:{{[0-9]+}}: warning: these constraints cannot all hold
    $display("%0d", std::randomize(x) with { wide == 1; !(wide == 1); });
    // WARN: :[[#@LINE+1]]:{{[0-9]+}}: warning: these constraints cannot all hold
    $display("%0d", std::randomize(x) with { color == RED; color inside {GREEN, BLUE}; });
    // WARN: :[[#@LINE+1]]:{{[0-9]+}}: warning: these constraints cannot all hold
    $display("%0d", std::randomize(x) with { pair.low == 1; pair.low inside {[2:$]}; });
    // WARN: :[[#@LINE+1]]:{{[0-9]+}}: warning: these constraints cannot all hold
    $display("%0d", std::randomize(x) with { list[1] >= 1 && list[1] <= 0; });
    // WARN: :[[#@LINE+1]]:{{[0-9]+}}: warning: these constraints cannot all hold
    $display("%0d", std::randomize(x) with { v != 1 || v != 1; v == 1; });
    // WARN: :[[#@LINE+1]]:{{[0-9]+}}: warning: these constraints cannot all hold
    $display("%0d", c.randomize() with { v == 1 -> x == 3; v == 1; x == 4; });
    // WARN: :[[#@LINE+1]]:{{[0-9]+}}: warning: these constraints cannot all hold
    $display("%0d", c.randomize() with { mode.m == 1; mode.m == 2; });
    // The block of the class can be off, so this has no warning.
    $display("%0d", d.randomize() with { v == 2; });
    d.k.constraint_mode(0);
    $display("%0d", std::randomize(x) with { v == 1; v != 2; });
    $display("%0d", std::randomize(x) with { list[0] == 1; list[1] == 1; });
    $display("%0d", std::randomize(x) with { v == 1 || v == 2; v inside {[1:2]}; });
    $display("%0d", std::randomize(x) with { get() == 1; get() != 2; });
    // CHECK-COUNT-10: {{^}}0{{$}}
    // CHECK-COUNT-4: {{^}}1{{$}}
  end
endmodule
