// RUN: %target_clang %target_pic -c %S/Inputs/dpi_impl.c -I%resource_dir/include -o %t.o
// RUN: talos -O3 --two-state --vpi=off --mlir-verify-each --mlir-timing --fallback-report=%t.jsonl %s %t.o -o %t.exe 2> %t.plan
// RUN: FileCheck %s --check-prefix=PLAN < %t.plan && FileCheck %s --check-prefix=SITE < %t.jsonl
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.exe 2>&1 | FileCheck %s --check-prefix=TWO
// RUN: talos -O3 --vpi=off %s %t.o -o %t.four
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.four > %t.four.out 2> %t.diag && FileCheck %s --check-prefix=DIAG < %t.diag
// RUN: talos -O0 --native-scheduler=generic --vpi=off %s %t.o -o %t.generic
// RUN: %t.generic | diff -u %t.four.out - && FileCheck %s --check-prefix=FOUR < %t.four.out

// The imported function writes its output on every activation. Its status
// check belongs to that activation. Independent clocked fragments can still
// run in the generated evaluator and observe the copied-out value.
module native_partial_dpi_checkpoint;
  import "DPI-C" function void dpi_void(input int value, output int doubled);
  import "DPI-C" function void dpi_checkpoint_step(input logic [3:0] source,
      inout int sum, output int ordinal, output logic [3:0] echo);

  bit clk;
  int count[16];
  int doubled, sampled, observed;
  int sum, ordinal, before_call, after_call;
  logic [3:0] echo, captured_echo;
  always #5 clk = ~clk;
  for (genvar i = 0; i < 16; ++i)
    always @(posedge clk) count[i] <= count[i] + i + 1;
  always @(*) dpi_void(count[15], doubled);
  // SITE-DAG: "kind":"checkpoint","loc":"{{.*}}native-partial-dpi-checkpoint.sv:[[#@LINE-1]]:{{[0-9]+}}","owner":"{{[^"]+}}","reason":"checkpoint-only-activation"
  always @(posedge clk) sampled <= doubled;
  // LRM 4.9.4, 35.5.1.3 and 35.6.2. The impure import increments a C
  // counter. Capture the old inout value before the call and the updated
  // value and four-state output immediately after copy-out.
  always @(posedge clk) begin
    // SITE-DAG: "kind":"checkpoint","loc":"{{.*}}native-partial-dpi-checkpoint.sv:[[#@LINE-1]]:{{[0-9]+}}","owner":"{{[^"]+}}","reason":"checkpoint-only-activation"
    before_call <= sum;
    dpi_checkpoint_step({count[0][0], 3'b1xz}, sum, ordinal, echo);
    after_call <= sum;
    captured_echo <= echo;
  end
  always @(posedge clk) begin
    fork observed <= sampled; join_none
  end

  initial begin
    repeat (10) @(negedge clk);
    $display("count=%0d doubled=%0d sampled=%0d observed=%0d",
             count[15], doubled, sampled, observed);
    $display("calls=%0d before=%0d after=%0d echo=%b",
             ordinal, before_call, after_call, captured_echo);
    $finish;
  end
endmodule

// PLAN: native eligibility: eligible=1 fully_eligible=0 cost_effective=1
// PLAN: eval executor inventory: tier1={{[1-9][0-9]*}}{{.*}}runtime_checkpoints={{[1-9][0-9]*}}
// TWO: count=160 doubled=320 sampled=288 observed=256
// TWO-NEXT: calls=10 before=45 after=55 echo=1100
// TWO: talos-signal-diagnostics
// TWO-SAME: eval_dispatches={{[1-9][0-9]*}}
// FOUR: count=160 doubled=320 sampled=288 observed=256
// FOUR-NEXT: calls=10 before=45 after=55 echo=11xz
// DIAG: talos-signal-diagnostics
// DIAG-SAME: aot_fallbacks=0
// DIAG-SAME: aot_checkpoints={{[1-9][0-9]*}}
// DIAG-SAME: eval_dispatches={{[1-9][0-9]*}}
