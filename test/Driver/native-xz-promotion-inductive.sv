// RUN: talos -emit-slang %s -o %t.slang
// RUN: talos-opt %t.slang --verify-each --pass-pipeline='builtin.module(test-talos-set-module-attributes{attrs="{schedule.native.max_inline_ops = 64 : i64}"},test-talos-native-backend{scheduler=auto sim-opt-level=3 timing=true},materialize-runtime-byte-globals,test-talos-lower-startup-lifecycle)' -o %t.mlir 2> %t.trace
// RUN: FileCheck %s --check-prefix=TRACE < %t.trace
// RUN: FileCheck %s --check-prefix=IR < %t.mlir
// RUN: talos-translate --mlir-to-llvmir %t.mlir | opt -passes='coro-early,coro-split<reuse-storage>,coro-cleanup,default<O2>' | %llc -filetype=obj -relocation-model=pic -o %t.o
// RUN: %target_cxx %t.o %runtime_link_flags -o %t.native && %t.native > %t.out && FileCheck %s < %t.out

// The optional two-state promotion budget bounds the cached copies of
// independent owners, whose checks fail whenever an input flips to X/Z. The
// clocked kernel stores an unknown constant on one path, so its copy checks
// the inductive root phase alone, which stays known once every inductive root
// is known, and is kept outside the budget. The combinational region also
// stores an unknown constant, but needs no such copy: its canonical body has a
// copy that tests every root it reads. The region reads only lane[1], so the
// assignment of lane[1] joins it, and the budget still drops three of the
// other five lane copies. Unknown lane bits read inside the copies must still
// reach q and result (IEEE 1800-2023 6.3.1).
// TRACE: four-state promotion: local=3 candidates=5 cost={{[0-9]+}} inductive=1
// IR-NOT: llvm.func @__talos_region_kernel_{{[0-9_]+}}.__talos_eval_body_0.__talos_two_state_0(
// IR: llvm.func @__talos_clocked_{{[0-9_]+}}.__talos_eval_body_0.__talos_two_state_0(
// IR-NOT: llvm.func @__talos_region_kernel_{{[0-9_]+}}.__talos_eval_body_0.__talos_two_state_0(
// CHECK: phase=1 q=xxxxxxxx result=xxxxxxxx
// CHECK-NEXT: phase=2 q=00010001 result=00100100
// CHECK-NEXT: phase=3 q=xxxxxxxx result=00100101
// CHECK-NEXT: phase=4 q=010110xx result=xxxxxxxx
// CHECK-NEXT: phase=5 q=xxxxxxxx result=xxxxxxxx
// CHECK-NEXT: phase=6 q=010111xx result=01010x0x
// CHECK-NEXT: phase=7 q=xxxxxxxx result=11001010
// CHECK-NEXT: phase=8 q=10100101 result=xxxxxxxx
// CHECK-NEXT: count=8

module native_xz_promotion_inductive;
  bit clk;
  logic [7:0] source[6];
  logic [7:0] lane[6];
  logic [7:0] step = 1, phase = 0, q, address, bank, result;
  int count;
  always #5 clk = ~clk;
  // The clocked kernel stores an unknown constant on one path, so only its
  // inductive roots step and phase guard its two-state copy.
  always @(posedge clk) count <= count + 1;
  always_ff @(posedge clk) phase <= phase + step;
  always_ff @(posedge clk) q <= phase[0] ? phase ^ lane[0] : 'x;
  // The two blocks read each other's outputs, so they form one region, which
  // also writes an unknown constant on one path and gets no inductive copy.
  always_comb begin
    address = phase + 8'd1;
    result = 'x;
    if (phase[1])
      result = bank ^ lane[1];
  end
  always_comb bank = address + step;
  for (genvar i = 0; i < 6; i++) begin
    assign lane[i] = {source[i][3:0], source[i][7:4]};
  end
  task automatic show();
    @(negedge clk);
    $display("phase=%0d q=%b result=%b", phase, q, result);
  endtask
  initial begin
    for (int i = 0; i < 6; i++) source[i] = i + 1;
    repeat (3) show();
    source[0] = 8'b10xz0101;
    source[1] = 8'b1x0z0101;
    repeat (3) show();
    source[0] = 8'h2a;
    source[1] = 8'h3c;
    repeat (2) show();
    $display("count=%0d", count);
    $finish;
  end
endmodule
