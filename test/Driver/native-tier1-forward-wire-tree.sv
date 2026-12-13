// RUN: talos -O2 --two-state --vpi=off --mlir-verify-each --mlir-timing --fallback-report=%t.plan %s -o %t.tree 2> %t.trace
// RUN: FileCheck %s --check-prefix=TREE < %t.trace && FileCheck %s --check-prefix=PLAN --implicit-check-not=local-feedback < %t.plan
// RUN: %t.tree | FileCheck %s --check-prefix=VALUE
// RUN: talos -O2 --two-state --vpi=off --mlir-verify-each --mlir-timing -DFEEDBACK --fallback-report=%t.ring.plan %s -o %t.ring 2> %t.ring.trace
// RUN: FileCheck %s --check-prefix=RING < %t.ring.trace && FileCheck %s --check-prefix=BACK < %t.ring.plan
// RUN: %t.ring > %t.ring.out && talos -O0 --two-state --native-scheduler=generic %s -DFEEDBACK -o %t.ref && %t.ref | diff -u %t.ring.out -

// Each assignment drives a separate lane. Only the feedback configuration
// publishes into its own upstream cone (IEEE 1800-2023 4.9.1, 6.6.1, 9.4.2).
module native_tier1_forward_wire_tree;
  bit clk;
  logic [7:0] data = 8'h25;
  wire [7:0] tree [15];
  for (genvar i = 0; i < 8; i++) begin
`ifdef FEEDBACK
    if (i == 0) assign tree[7] = data[0] ? tree[0] : 8'b0;
    else
`endif
    assign tree[7+i] = data[i] ? 8'(1 << i) : 8'b0;
  end
  for (genvar i = 0; i < 7; i++)
    assign tree[i] = tree[2*i+1] | tree[2*i+2];
  int count, previous;
  always #5 clk = ~clk;
  always @(posedge clk) count <= count + 1;
  always @(posedge clk) begin
    fork previous <= count; join_none
  end
  initial begin
    repeat (2) @(negedge clk);
    $display("first=%0d", tree[0]);
    data = 8'hff;
    @(negedge clk);
    $display("second=%0d previous=%0d", tree[0], previous);
    data = 0;
    @(negedge clk);
    $display("cleared=%0d", tree[0]);
    $finish;
  end
endmodule
// Each inner node watches only the two lanes it reads, so one group holds all.
// TREE: talos fusion planning: {{.*}} groups=1 members=7
// TREE: talos eval executor inventory: tier1=16 tier2=0 runtime_checkpoints=1
// PLAN: "kind":"checkpoint"
// RING: talos eval executor inventory: tier1={{[0-9]+}} tier2={{[1-9][0-9]*}} runtime_checkpoints=1
// BACK: "kind":"tier2"
// VALUE: first=37
// VALUE-NEXT: second=255 previous=2
// VALUE-NEXT: cleared=0
