// RUN: talos -emit-slang %s | talos-opt --test-talos-native-backend='scheduler=eval timing=true' -o %t.mlir 2> %t.trace
// RUN: FileCheck %s --check-prefix=TRACE < %t.trace
// RUN: FileCheck %s < %t.mlir

// A whole-root NBA, a part-select NBA and an indexed part-select NBA overlap on
// one 128-bit root, so the root keeps its ordered commits (IEEE 1800-2023
// 4.6(b), 10.4.2) and each site records its 64-bit chunks in the generated
// ordered queue. The managed string keeps the initial process on the runtime,
// so the design runs on the shared runtime calendar, whose ordered drain this
// is. Every staging of a fixed-target site captures the same target (4.9.4),
// so the drain commits its chunks at their certified offsets: one case for
// bit 0 and one for bit 64, with no record offset to clip. The indexed site
// has no fixed target and keeps one case that clips its record's offset.
// TRACE: talos eval runtime-calendar eligibility: {{.*}} eligible=1
// TRACE: talos NBA root keeps ordered commits: root=0 width=128 semantic-sites=3 independent-lanes=0
// TRACE: talos eval ordered NBA commit cases: fixed-offset=2 dynamic-offset=1 atomic=0
// The sites whose records fit one word keep their exact keys in the switch
// that starts each drain iteration. Chunk records of the 128-bit site branch
// on their source site, then on their chunk number.
// CHECK-LABEL: llvm.func internal @__talos_eval_ordered_nba_commit_v1(
// CHECK: llvm.switch %[[SITE:.*]] : i64, ^[[CHUNKED:bb[0-9]+]] [
// CHECK-NEXT: 3: ^bb{{[0-9]+}},
// CHECK-NEXT: 1: ^bb{{[0-9]+}},
// CHECK-NEXT: 4: ^bb{{[0-9]+}}
// CHECK-NEXT: ] {native.state_bases_per_iteration}
// CHECK: ^[[CHUNKED]]:
// CHECK-NEXT: llvm.icmp "slt" %[[SITE]], %{{.*}} : i64
// CHECK: %[[SOURCE:.*]] = llvm.and %[[SITE]], %{{.*}} : i64
// CHECK: llvm.switch %[[SOURCE]] : i64, ^bb{{[0-9]+}} [
// CHECK-NEXT: 2: ^[[SOURCE2:bb[0-9]+]],
// CHECK-NEXT: 0: ^bb{{[0-9]+}}
// CHECK-NEXT: ]
// CHECK-NEXT: ^[[SOURCE2]]:
// CHECK-NEXT: llvm.switch %{{.*}} : i64, ^bb{{[0-9]+}} [
// CHECK-NEXT: 0: ^bb{{[0-9]+}},
// CHECK-NEXT: 1: ^bb{{[0-9]+}}
// CHECK-NEXT: ]

module ordered_fixed_offset_chunks;
  logic clk = 0;
  logic [127:0] wide = 0;
  logic [31:0] mix;
  int changes = 0;

  always #5 clk = ~clk;
  always @(*) mix = wide[127:96] ^ wide[31:0];
  always @(mix) changes = changes + 1;

  always @(posedge clk) begin
    wide <= {64'd0, wide[63:0] + 64'd1};
    wide[127:64] <= {wide[127:120] + 8'd1, 56'h0};
  end

  initial begin
    automatic string message;
    message = "ordered";
    for (int k = 0; k < 4; k++) @(posedge clk) wide[k*16 +: 16] <= 16'h5a5a;
    #36;
    $display("%s top=%0d changes=%0d mix=%h", message, wide[127:120], changes,
             mix);
    $finish;
  end
endmodule
