// RUN: talos -emit-slang %s -o %t.slang
// RUN: talos-opt %t.slang --verify-each --pass-pipeline='builtin.module(test-talos-set-module-attributes{attrs="{schedule.native.max_inline_ops = 32 : i64}"},test-talos-native-backend{scheduler=auto sim-opt-level=2 timing=true clocked-kernels=off},materialize-runtime-byte-globals,test-talos-lower-startup-lifecycle)' -o %t.mlir 2> %t.trace && FileCheck %s --check-prefix=SPARSE < %t.trace
// RUN: talos-opt %t.slang --verify-each --pass-pipeline='builtin.module(test-talos-set-module-attributes{attrs="{schedule.native.max_inline_ops = 0 : i64}"},test-talos-native-backend{scheduler=auto sim-opt-level=2 timing=true clocked-kernels=off})' -o /dev/null 2> %t.full && FileCheck %s --check-prefix=SLOTS < %t.full
// RUN: talos-translate --mlir-to-llvmir %t.mlir | opt -passes='coro-early,coro-split<reuse-storage>,coro-cleanup,default<O2>' | %llc -filetype=obj -relocation-model=pic -o %t.o
// RUN: %target_cxx %t.o %runtime_link_flags -o %t.native && %t.native > %t.out && FileCheck %s < %t.out
// RUN: talos -O0 --native-scheduler=generic --vpi=off %s -o %t.ref && %t.ref | diff -u %t.out -

// Each wide assignment needs four lanes. The clocked pulse requires ordered
// delivery even when its final value equals its initial value (4.6, 9.4.2).
// SPARSE: four-state NBA slots: ordered-sites=2 candidate-lanes=8
// SPARSE: native NBA batch: {{.*}} slots=0
// SLOTS: native NBA batch: {{.*}} slots=2
// CHECK: 2 z:2 0:1
// CHECK: 4 x:4 z:3
// CHECK: 9 0:9 x:8
// CHECK: edges=14 prev=13

module native_four_state_wide_slot_budget;
  bit clk;
  logic [193:0] data = '0, q = '0, sampled;
  int count, prev, edges;
  logic [127:0] pulse = 0;
  always @(posedge pulse[0]) edges += 1;
  always @(posedge clk) begin
    pulse[0] <= 1'b1;
    pulse[0] <= 1'b0;
  end
  always #5 clk = ~clk;
  always @(posedge clk) count <= count + 1;
  always @(posedge clk) begin fork prev <= count; join_none end
  always @(posedge clk) q <= data;
  always @(posedge clk) sampled <= q;
  initial begin
    repeat (2) @(negedge clk);
    for (int i = 0; i < 12; i++) begin
      data[3:0] = i;
      if (i == 2) data[150] = 1'bz;
      if (i == 4) data[150] = 1'bx;
      if (i == 9) data[150] = 0;
      @(negedge clk);
      if (q !== data) $fatal;
      $display("%0d %b:%0d %b:%0d", i, q[150], q[3:0], sampled[150], sampled[3:0]);
    end
    if (edges != 14 || prev != 13) $fatal(1, "edges=%0d prev=%0d", edges, prev);
    $display("edges=%0d prev=%0d", edges, prev);
    $finish;
  end
endmodule
