// RUN: talos -emit-talos %s | talos-opt --test-talos-native-backend='scheduler=auto timing=true fallback-report=true' -o %t.mlir 2> %t.trace
// RUN: FileCheck %s --check-prefix=TRACE < %t.trace
// RUN: FileCheck %s < %t.mlir
// RUN: talos -emit-talos -GW=128 %s | talos-opt --test-talos-native-backend='scheduler=auto timing=true fallback-report=true' -o /dev/null 2> %t.small
// RUN: FileCheck %s --check-prefix=SMALL < %t.small

// The assertion already requires a partial plan. The always procedure
// alternates between its two event controls (IEEE 1800-2023 9.2.2.1,
// 9.4.2). Neither has an independent generated activation. A small
// bank cannot pay for the split, so Auto falls back to the runtime.
// SMALL: partial eval disabled: fanout owner without a direct body
// SMALL: talos fallback: {{.*}}"reason":"partial-auto-fallback"
// TRACE: withheld actor: {{.*}}reason=repeating procedure requires a runtime continuation
// TRACE-NOT: partial eval disabled
// TRACE: talos eval executor inventory: tier1={{[1-9][0-9]*}}
// CHECK: llvm.func @__talos_eval_dispatch_v1

module partial_no_direct_body #(parameter W=384);
  bit clk = 0, f = 1;
  bit [2:0] c = 0;
  int d, bank[W];
  always #5 clk = ~clk;
  always_ff @(posedge clk) c <= c + 1;
  for (genvar i = 0; i < W; ++i)
    always_ff @(posedge clk) bank[i] <= bank[i] + c + i;
  always begin
    @(posedge clk) d <= 1;
    @(negedge clk) d <= 2;
  end
  assert property (@(posedge clk) c == 7 |-> f);
  initial #100 $finish;
endmodule
