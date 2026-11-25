// RUN: %target_clang %target_pic -c %S/Inputs/dpi_impl.c -I%resource_dir/include -o %t.o
// RUN: talos -O3 --two-state --vpi=off --mlir-verify-each --fallback-report=%t.plan %s %t.o -o %t.exe
// RUN: FileCheck %s --check-prefix=PLAN --implicit-check-not=checkpoint-only-activation < %t.plan
// RUN: %t.exe | FileCheck %s
// RUN: talos -O0 --native-scheduler=generic --two-state --vpi=off %s %t.o -o %t.ref && %t.ref | FileCheck %s
// RUN: talos -O3 --vpi=off --mlir-verify-each --fallback-report=%t.four.plan %s %t.o -o %t.four && FileCheck %s --check-prefix=PLAN --implicit-check-not=checkpoint-only-activation < %t.four.plan && %t.four | FileCheck %s --check-prefix=FOUR
// RUN: talos -O3 --two-state --vpi=off -DHAS_CONTEXT --fallback-report=%t.context.plan %s %t.o -o %t.context
// RUN: FileCheck %s --check-prefix=CONTEXT < %t.context.plan && %t.context | FileCheck %s
//
// The non-pure function updates a C counter once per clock and copies out
// its inout and output values before the following SV statement (35.6.2).
// A context import elsewhere in the design retains the checkpoint route.
module native_inline_dpi_word;
  import "DPI-C" function void dpi_checkpoint_step(input logic [3:0] source,
      inout int sum, output int ordinal, output logic [3:0] echo);
`ifdef HAS_CONTEXT
  import "DPI-C" context function int dpi_add(input int value);
`endif
  import "DPI-C" function logic dpi_unknown_from_bit(input bit which);
  logic fresh, prior;
  bit clk;
  int count[16], previous, sum, calls, observed;
  logic [3:0] echo;
  always #5 clk = ~clk;
  for (genvar i = 0; i < 16; ++i)
    always @(posedge clk) count[i] <= count[i] + i + 1;
  always @(posedge clk) begin
    // CONTEXT: "kind":"checkpoint","loc":"{{.*}}native-inline-dpi-word.sv:[[#@LINE-1]]:{{[0-9]+}}","owner":"{{[^"]+}}","reason":"checkpoint-only-activation"
    dpi_checkpoint_step({count[0][0], 3'b1xz}, sum, calls, echo);
    observed = sum + echo;
    prior = fresh;
    fresh = dpi_unknown_from_bit(count[0][0]);
  end
  always @(posedge clk) begin
    fork previous <= count[15]; join_none
  end
  initial begin
`ifdef HAS_CONTEXT
    if (dpi_add(7) != 12) $fatal;
`endif
    repeat (10) @(negedge clk);
    $display("calls=%0d sum=%0d observed=%0d previous=%0d count=%0d",
             calls, sum, observed, previous, count[15]);
    $display("DPI copy-out calls=%0d sum=%0d echo=%b", calls, sum, echo);
    $display("foreign results=%b,%b", prior, fresh);
    $finish;
  end
endmodule
// FOUR: DPI copy-out calls=10 sum=55 echo=11xz
// FOUR-NEXT: foreign results=x,z
// PLAN: "kind":"checkpoint"
// CHECK: calls=10 sum=55 observed=67 previous=144 count=160
