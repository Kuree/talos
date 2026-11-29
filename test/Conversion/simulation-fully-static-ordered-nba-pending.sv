// RUN: talos -emit-slang %s | talos-opt --test-talos-native-backend='scheduler=auto timing=true' -o %t.mlir 2> %t.trace
// RUN: FileCheck %s --check-prefix=TRACE < %t.trace
// RUN: FileCheck %s < %t.mlir

// Two processes assign all of `wide`, so its NBAs keep their execution order
// in one ordered queue (IEEE 1800-2023 4.6(b), 10.4.2), and the design is
// fully static. Without the shared runtime calendar, the root still keeps its
// own pending bit. A capture of its current value is not an update event
// (4.3), so it is dropped unless an earlier record of the same root, or a
// runtime NBA, is pending; that write would restore the value. Records of
// other roots no longer keep it.
// TRACE: talos NBA root keeps ordered commits: root=0 width=128
// The ten scalar roots would cost more as direct commits than as the bounded
// loop, but a fully static schedule commits them at every NBA region and
// keeps the direct form.
// TRACE: talos static NBA scalar commits: roots=10 {{.*}}fully-static=1 form=direct

// CHECK-LABEL: llvm.func @{{unit_[0-9]+}}.__talos_eval_body_0(
// CHECK: %[[BITS:[^ ]+]] = llvm.mlir.addressof @__talos_eval_fifo_pending_roots_v1
// CHECK: %[[WORD:[^ ]+]] = llvm.load %[[BITS]] {
// CHECK-NEXT: %[[OWN:[^ ]+]] = llvm.and %[[WORD]],
// CHECK-NEXT: %[[LOCAL:[^ ]+]] = llvm.or %{{[^ ]+}}, %[[OWN]]
// The runtime is asked only when nothing of `wide` is pending here and the
// capture leaves it unchanged; otherwise the capture is recorded anyway.
// CHECK-NEXT: %[[QUIET:[^ ]+]] = llvm.icmp "eq" %[[LOCAL]],
// CHECK-NEXT: %[[SAME:[^ ]+]] = llvm.icmp "eq" %[[CHANGE:[^ ]+]],
// CHECK-NEXT: %[[ASK:[^ ]+]] = llvm.and %[[QUIET]], %[[SAME]]
// CHECK-NEXT: llvm.cond_br %[[ASK]], ^[[QUERY:bb[0-9]+]], ^[[JOIN:bb[0-9]+]](
// CHECK: ^[[QUERY]]:
// CHECK-NEXT: llvm.call @talos_rt_v1_eval_nba_runtime_pending(
// CHECK: ^[[JOIN]](%[[ANSWER:[^:]+]]: i64):
// CHECK-NEXT: %[[PENDING:[^ ]+]] = llvm.or %[[LOCAL]], %[[ANSWER]]
// CHECK-NEXT: llvm.or %[[CHANGE]], %[[PENDING]]
// A queued capture sets its root's bit.
// CHECK: llvm.load %[[BITS]] {
// CHECK-NEXT: llvm.or
// CHECK-NEXT: llvm.store %{{[^ ]+}}, %[[BITS]] {
// The drain empties the queue and clears every bit with it.
// CHECK-LABEL: llvm.func @__talos_aot_static_nba_commit_v1(
// CHECK: %[[DRAINED:[^ ]+]] = llvm.mlir.addressof @__talos_eval_fifo_pending_roots_v1
// CHECK: llvm.store %{{[^ ]+}}, %{{[^ ]+}} {alignment = 4 : i64} : i32, !llvm.ptr
// CHECK-NEXT: "llvm.intr.memset"(%[[DRAINED]],
module simulation_fully_static_ordered_nba_pending;
  logic clk = 0;
  logic [127:0] wide = 0;
  logic [7:0] a = 0;
  logic [63:0] data = 0;
  wire [7:0] parity;
  int seen = 0;
  always #5 clk = ~clk;
  always @(posedge clk) begin
    a <= a + 8'd1;
    data <= {data[55:0], a};
    if (a[0]) wide <= {120'd0, a};
  end
  always @(posedge clk)
    if (!a[0]) wide <= {112'd0, a, 8'd0};
  always @(wide) seen++;
  for (genvar i = 0; i < 8; ++i) begin : g
    localparam W = i % 7 == 0 ? 1 : i % 7 == 1 ? 7 :
                   i % 7 == 2 ? 9 : i % 7 == 3 ? 17 :
                   i % 7 == 4 ? 33 : i % 7 == 5 ? 63 : 64;
    logic [W-1:0] q;
    always @(posedge clk) q <= data[W-1:0];
    assign parity[i] = ^q;
  end
  initial #100 $finish;
endmodule
