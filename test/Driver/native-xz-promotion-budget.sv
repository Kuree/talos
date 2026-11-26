// RUN: talos -emit-slang %s -o %t.slang
// RUN: talos-opt %t.slang --verify-each --pass-pipeline='builtin.module(test-talos-set-module-attributes{attrs="{schedule.native.max_inline_ops = 24 : i64}"},test-talos-native-backend{scheduler=auto sim-opt-level=2 timing=true},materialize-runtime-byte-globals,test-talos-lower-startup-lifecycle)' -o %t.mlir 2> %t.trace
// RUN: FileCheck %s --check-prefix=SMALL < %t.trace
// RUN: talos-opt %t.slang --verify-each --pass-pipeline='builtin.module(test-talos-set-module-attributes{attrs="{schedule.native.max_inline_ops = 0 : i64}"},test-talos-native-backend{scheduler=auto sim-opt-level=2 timing=true},materialize-runtime-byte-globals,test-talos-lower-startup-lifecycle)' -o /dev/null 2> %t.unlimited && FileCheck %s --check-prefix=FULL --implicit-check-not="four-state promotion: local=" < %t.unlimited
// RUN: talos-translate --mlir-to-llvmir %t.mlir | opt -passes='coro-early,coro-split<reuse-storage>,coro-cleanup,default<O2>' | %llc -filetype=obj -relocation-model=pic -o %t.o
// RUN: %target_cxx %t.o %runtime_link_flags -o %t.native && %t.native > %t.out && FileCheck %s < %t.out
// RUN: talos -O0 --native-scheduler=generic --vpi=off %s -o %t.ref && %t.ref | diff -u %t.out -

// Six independent copies share a clocked testbench with a runtime-owned fork.
// A small code budget retains one cached proof; the other five propagate
// both packed planes. Both plans must keep the fork's checkpoint.
// SMALL: four-state promotion: local=5 candidates=6 cost={{[0-9]+}} inductive=0
// SMALL: eval executor inventory: tier1=7 tier2=0 runtime_checkpoints=1
// FULL: eval executor inventory: tier1=7 tier2=0 runtime_checkpoints=1
// CHECK: known=00010000,01100000
// CHECK-NEXT: ambiguous=010110xz,01100000
// CHECK-NEXT: recovered=10100010 previous=3

module native_xz_promotion_budget;
  bit clk;
  logic [7:0] source[6];
  logic [7:0] lane[6];
  int count, previous;
  always #5 clk = ~clk;
  always @(posedge clk) count <= count + 1;
  always @(posedge clk) begin fork previous <= count; join_none end
  for (genvar i = 0; i < 6; i++) begin
    assign lane[i] = {source[i][3:0], source[i][7:4]};
  end
  initial begin
    for (int i = 0; i < 6; i++) source[i] = i + 1;
    repeat (2) @(negedge clk);
    $display("known=%b,%b", lane[0], lane[5]);
    source[0] = 8'b10xz0101;
    @(negedge clk);
    $display("ambiguous=%b,%b",lane[0], lane[5]);
    source[0] = 8'h2a;
    @(negedge clk);
    $display("recovered=%b previous=%0d",lane[0], previous);
    $finish;
  end
endmodule
