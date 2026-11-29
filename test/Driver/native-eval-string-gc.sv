// RUN: talos -O3 --two-state --vpi=off --mlir-timing %s -o %t.exe 2> %t.plan
// RUN: FileCheck %s --check-prefix=PLAN < %t.plan
// RUN: env TALOS_RT_GC_THRESHOLD=1 TALOS_RT_GC_DIAGNOSTICS=1 TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.exe > %t.out 2>&1
// RUN: FileCheck %s < %t.out

// IEEE 1800-2023 6.16: a clocked process builds a string in a local variable
// over a loop, in generated eval code. Its allocations enter the activation's
// GC lane, and the loop's polled collection point collects there: with a
// one-byte threshold the collector runs inside the activation (beyond the
// designated collections between activations), so the accumulated string must
// stay rooted across each collection.
module native_eval_string_gc;
  logic clk = 0;
  int cycle = 0, total = 0;
  string log_s = "";
  always #5 clk = ~clk;
  always @(posedge clk) begin
    automatic string acc = "";
    for (int i = 0; i < cycle % 4 + 12; i++)
      acc = {acc, "abcdefgh"};
    cycle <= cycle + 1;
    total = total + acc.len();
    log_s = {log_s, acc.substr(acc.len() - 3, acc.len() - 1), ","};
    if (cycle == 20) begin
      $display("%s total=%0d", log_s, total);
      $finish;
    end
  end
endmodule

// PLAN-NOT: compiling again with the generic scheduler
// PLAN: eval executor inventory: {{.*}}runtime_checkpoints=0
// CHECK: fgh,fgh,fgh,fgh,fgh,fgh,fgh,fgh,fgh,fgh,fgh,fgh,fgh,fgh,fgh,fgh,fgh,fgh,fgh,fgh,fgh, total=2256
// CHECK: talos-signal-diagnostics
// CHECK-SAME: aot_checkpoints=0
// CHECK: talos-gc-diagnostics collections={{[1-9][0-9][0-9]+}} designated={{[0-9][0-9]?}} 
