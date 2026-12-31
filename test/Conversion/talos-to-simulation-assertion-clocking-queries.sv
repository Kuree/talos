// RUN: talos --std=1800-2023 -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s --implicit-check-not=failed
// RUN: talos --std=1800-2023 -DDYN_SIZE -emit-slang %s | not talos-opt --convert-slang-to-talos '--lower-talos-to-sim=opt-level=0' -o /dev/null 2>&1 | FileCheck %s --check-prefix=BAD
// RUN: talos --std=1800-2023 -DDYN_BITS -emit-slang %s | not talos-opt --convert-slang-to-talos '--lower-talos-to-sim=opt-level=0' -o /dev/null 2>&1 | FileCheck %s --check-prefix=BAD
// RUN: talos --std=1800-2023 -DBAD_DIM -emit-slang %s | not talos-opt --convert-slang-to-talos '--lower-talos-to-sim=opt-level=0' -o /dev/null 2>&1 | FileCheck %s --check-prefix=BAD

// IEEE 1800-2023 16.5.1, 20.6, 20.7: data and array query functions whose
// result depends only on static types or fixed dimensions do not sample their
// clocking-block input operand, while queries that read runtime state (such as
// dynamic array $size/$bits or a non-#1step dimension argument) still require
// #1step sampling. With a constant dimension only that dimension counts. The
// dimensions of a declaration precede those of the type that it names (7.4.4).
// A scalar has one dimension (6.22.2, 20.7).
module top;
  typedef bit [1:5] five;
  typedef five four[0:3];
  parameter int P = $;
  bit clk;
  int a[1:4];
  five [1:10] ten;
  four eight[0:7];
  int dyn[];
  int mat[2][];
  logic scalar;
  int sel = 1;
  int dim = 1;
  int x;

  always #5 clk = !clk;

  clocking cb @(posedge clk);
    input #0 a;
    input #0 dyn;
    input #0 dim;
    input #0 ten, eight, sel, scalar;
  endclocking

  assert property (@(posedge clk)
      $size(cb.a) == 4 && $left(cb.a) == 1 && $right(cb.a) == 4 &&
      $low(cb.a) == 1 && $high(cb.a) == 4 && $increment(cb.a) == -1 &&
      $size(cb.a, dim) == 4 && $dimensions(cb.a) == 2 &&
      $unpacked_dimensions(cb.a) == 1 && $dimensions(cb.dyn) == 2 &&
      $bits(cb.a) == 128 && $isunbounded(P) && $dimensions(cb.scalar) == 1)
      else $display("failed");

`ifdef DYN_SIZE
  always @(posedge clk) x = $sampled($size(cb.dyn));
`elsif DYN_BITS
  always @(posedge clk) x = $sampled($bits(cb.dyn));
`elsif BAD_DIM
  always @(posedge clk) x = $sampled($size(cb.a, cb.dim));
`endif
  // BAD: error: IEEE 1800-2023 16.5.1 requires a clocking block input used by a sampled value function to have #1step sampling

  always @(posedge clk)
    x = $past(x + $left(cb.a));

  initial begin
    @(posedge clk);
    $display("%0d %0d %0d %0d %0d %0d %0d %0d %0s %0d %0d %0d",
             $sampled($size(cb.a)), $sampled($left(cb.a)),
             $sampled($right(cb.a)), $sampled($low(cb.a)),
             $sampled($high(cb.a)), $sampled($increment(cb.a)),
             $sampled($dimensions(cb.a)),
             $sampled($unpacked_dimensions(cb.a)),
             $sampled($typename(cb.a)),
             $sampled($bits(cb.a)),
             $sampled($dimensions(cb.dyn)),
             $sampled($isunbounded(P)));
    $display("%0d %0d %0d %0d %0d %0d %0d", $sampled($size(cb.ten)),
             $sampled($size(cb.ten, 2)), $sampled($size(cb.eight)),
             $sampled($size(cb.eight, 2)), $sampled($size(cb.eight, 3)),
             $sampled($size(cb.ten, dim)), $sampled($size(mat[cb.sel], 2)));
    @(negedge clk) $finish(0);
  end
endmodule

// CHECK: 4 1 4 1 4 -1 2 1 int$[1:4] 128 2 1
// CHECK-NEXT: 10 5 8 4 5 10 32
