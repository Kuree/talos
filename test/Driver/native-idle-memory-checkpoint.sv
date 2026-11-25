// RUN: talos -O3 --two-state --vpi=off --mlir-verify-each --mlir-timing %s -o %t.exe 2> %t.plan && FileCheck %s --check-prefix=PLAN < %t.plan
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.exe > %t.out 2>&1
// RUN: FileCheck %s --check-prefix=RESULT < %t.out && FileCheck %s --check-prefix=IDLE < %t.out
// RUN: talos -O0 --native-scheduler=generic --two-state --vpi=off %s -o %t.ref && %t.ref | FileCheck %s --check-prefix=RESULT
// RUN: talos -O3 --two-state --vpi=off -DPREFIX_WRITE %s -o %t.prefix && %t.prefix > %t.prefix.out && FileCheck %s --check-prefix=RESULT < %t.prefix.out && FileCheck %s --check-prefix=PREFIX < %t.prefix.out
// RUN: talos -O3 --vpi=off --mlir-timing %s -o %t.four 2> %t.four.plan && FileCheck %s --check-prefix=PLAN < %t.four.plan
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.four > %t.four.out 2>&1 && FileCheck %s --check-prefix=IDLE < %t.four.out && FileCheck %s --check-prefix=RESULT < %t.four.out

module native_idle_memory_checkpoint;
  bit clk;
  logic issue;
  int count[16], previous, ack, ticks;
  int mem[int];
  always #5 clk = ~clk;
  for (genvar i = 0; i < 16; ++i)
    always @(posedge clk) count[i] <= count[i] + i + 1;
  always @(posedge clk) begin
    fork previous <= count[15]; join_none
  end

  // Two edges access the associative array. The optional prefix makes all
  // 39 activations observable, including both long runs of inactive edges.
  always @(posedge clk) begin
`ifdef PREFIX_WRITE
    ticks <= ticks + 1;
`endif
    if (issue) begin
      mem[count[0]] = count[15];
      ack <= ack + 1;
    end
  end

  initial begin
    issue = 1'bx;
    repeat (3) @(negedge clk);
    issue = 1;
    @(negedge clk);
    issue = 1'bz;
    repeat (31) @(negedge clk);
    issue = 1;
    @(negedge clk);
    issue = 0;
    repeat (3) @(negedge clk);
    $display("ack=%0d size=%0d data=%0d,%0d count=%0d previous=%0d",
             ack, mem.num(), mem[3], mem[35], count[0], previous);
    $display("ticks=%0d", ticks);
    $finish;
  end
endmodule

// PLAN: talos idle checkpoint guard:
// RESULT: ack=2 size=2 data=48,560 count=39 previous=608
// PREFIX: ticks=39
// IDLE: ticks=0
// 39 fork activations plus the two memory transactions.
// IDLE: aot_fallbacks=0 aot_checkpoints=41 aot_terminal_checkpoints=
