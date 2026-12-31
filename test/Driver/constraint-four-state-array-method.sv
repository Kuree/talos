// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: not --status=19 %t/native 2> %t.err | FileCheck %s
// RUN: FileCheck %s --check-prefix=SYMBOLS --implicit-check-not='error:' < %t.err

// A constraint may reduce an array of four-state elements that randomize() does
// not change (IEEE 1800-2023 7.12.3, 18.5). A result with X or Z makes
// randomize() return 0 (18.3).
module top;
  class C;
    rand int x, y, z, w;
    logic [3:0] list[$] = '{1, 2, 4};
    logic [3:0] fixed[2] = '{9, 3};
    integer names[string] = '{"a": 5, "b": 6};
    constraint c {
      x == list.sum() with (int'(item));
      y == list.sum();
      z == fixed.or();
      w == names.sum() with (item + 1);
    }
  endclass
  C c = new;
  initial begin
    // CHECK: 1 7 7 11 13
    $write("%0d ", c.randomize());
    $display("%0d %0d %0d %0d", c.x, c.y, c.z, c.w);
    // CHECK-NEXT: 0
    c.fixed[1] = 4'bx;
    $display("%0d", c.randomize());
    c.fixed[1] = 3;
    c.names["a"] = 'x;
    // CHECK-NEXT: 0
    $display("%0d", c.randomize());
  end
endmodule
// SYMBOLS: constraint-four-state-array-method.sv:18:7: error: constraint state contains X or Z
// SYMBOLS: constraint-four-state-array-method.sv:19:7: error: constraint state contains X or Z
