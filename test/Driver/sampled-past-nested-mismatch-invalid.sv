// RUN: not talos --std=1800-2023 -emit-llvm -DDIFF_EDGE %s 2>&1 | FileCheck %s
// RUN: not talos --std=1800-2023 -emit-llvm -DDIFF_CLK %s 2>&1 | FileCheck %s
// RUN: not talos --std=1800-2023 -emit-llvm -DDIFF_INNER_GATE %s 2>&1 | FileCheck %s --check-prefix=GATE
// RUN: not talos --std=1800-2023 -emit-llvm -DDIFF_OUTER_GATE %s 2>&1 | FileCheck %s --check-prefix=GATE

// IEEE 1800-2023 16.9.3: nested histories in a conditional statement whose
// clocks or gates really differ remain rejected.
module top;
  bit c, c2;
  bit en = 1;
  int n;
  always #2 c = !c;
  always #3 c2 = !c2;
  always @(negedge c) begin
    n <= n + 1;
    en <= !en;
  end
  always @(posedge c)
    for (int i = 0; i < 1; i++)
`ifdef DIFF_EDGE
      $display("%0d", $past($past(n + i, 1, , @(negedge c))));
`elsif DIFF_CLK
      $display("%0d", $past($past(n + i, 1, , @(posedge c2))));
`elsif DIFF_INNER_GATE
      $display("%0d", $past($past(n + i, 1, en)));
`elsif DIFF_OUTER_GATE
      $display("%0d", $past($past(n + i), 1, en));
`endif
endmodule

// CHECK: error: unsupported operand of '$past' in a conditional statement
// GATE: error: Nested $past in this loop needs the same gate on both calls
