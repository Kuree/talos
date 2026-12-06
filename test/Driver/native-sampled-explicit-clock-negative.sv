// RUN: not talos --std=1800-2023 -emit-llvm -DMISMATCH %s 2>&1 | FileCheck %s --check-prefix=MISMATCH
// RUN: not talos --std=1800-2023 -emit-llvm -DCOMPUTED %s 2>&1 | FileCheck %s --check-prefix=COMPUTED
// RUN: not talos --std=1800-2023 -emit-llvm %s 2>&1 | FileCheck %s --check-prefix=UNBOUND

module native_sampled_explicit_clock_negative;
  logic clk = 0;
  logic other = 0;
  logic mem [2];

`ifdef MISMATCH
  always @(posedge clk)
    $display("%b", $past(mem[0], , , @(posedge other)));
`elsif COMPUTED
  bad_operand: assert property (@(posedge clk)
      $past(mem[0], , , @(posedge other)));
`else
  initial begin
    #1 $display("%b", $changed(mem[0], @(posedge clk)));
  end
`endif
endmodule

// MISMATCH: error: $past on a clock other than its procedure's currently requires whole packed static variable operands
// COMPUTED: error: clocked sampled values require statically descriptor-bound source, gate, clock-iff condition, and clock signals
// UNBOUND: error: $changed explicit clock outside a procedure clocked by it currently requires whole packed static variable operands
