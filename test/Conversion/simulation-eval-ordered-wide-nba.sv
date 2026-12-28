// RUN: talos -emit-slang %s | talos-opt --test-talos-native-backend='scheduler=eval timing=true' -o %t.mlir 2> %t.trace
// RUN: FileCheck %s --check-prefix=TRACE < %t.trace
// RUN: FileCheck %s --implicit-check-not='llvm.call @talos_rt_v1_scheduler_execute_aot_actor' < %t.mlir

// Two whole-root NBAs with a 128-bit payload write the same root in one
// activation. IEEE 1800-2023 4.6(b) and 10.4.2 perform both updates in order,
// so bit 0 and bit 100 each see a 0 -> 1 -> 0 pulse that the edge watchers
// count (9.4.2).
// The root keeps ordered commits: each site stages both 128-bit planes and
// reserves an entry in the generated ordered NBA queue, which the commit hands
// to the runtime's ordered entry point at the barrier. The datapath still runs
// through the generated evaluator, without a runtime actor checkpoint.
// TRACE: talos NBA root keeps ordered commits: root=0 width=128 semantic-sites=2
// CHECK-LABEL: llvm.func @unit_10.__talos_eval_body_0(
// CHECK: %[[QUEUE:.*]] = llvm.mlir.addressof @__talos_eval_ordered_nba_queue_v1
// CHECK: llvm.store %{{.*}}, %{{.*}} {alignment = 1 : i64} : i128, !llvm.ptr
// CHECK-NEXT: llvm.store %{{.*}}, %{{.*}} {alignment = 1 : i64} : i128, !llvm.ptr
// CHECK: llvm.call @talos_rt_v1_eval_nba_reserve_records(%{{.*}}, %[[QUEUE]], %{{.*}})
// CHECK: llvm.store %{{.*}}, %{{.*}} {alignment = 1 : i64} : i128, !llvm.ptr
// CHECK-NEXT: llvm.store %{{.*}}, %{{.*}} {alignment = 1 : i64} : i128, !llvm.ptr
// CHECK: llvm.call @talos_rt_v1_eval_nba_reserve_records(%{{.*}}, %[[QUEUE]], %{{.*}})
// CHECK-LABEL: llvm.func @__talos_eval_dispatch_v1(
// Every queued record here is a 64-bit chunk of a 128-bit site, so the switch
// that starts each drain iteration has no exact site. A chunk record branches
// on its source site (the low 48 bits), then on its chunk number (bits 48-62),
// with a case for each of its two chunks.
// All commit functions that find a record in the queue call one drain.
// CHECK-LABEL: llvm.func internal @__talos_eval_ordered_nba_commit_v1(
// CHECK: llvm.call @__talos_aot_ordered_nba_drain_v1(
// CHECK-LABEL: llvm.func internal @__talos_aot_ordered_nba_drain_v1(
// CHECK-DAG: %[[CHUNK_MASK:.*]] = llvm.mlir.constant(32767 : i64) : i64
// CHECK-DAG: %[[CHUNK_SHIFT:.*]] = llvm.mlir.constant(48 : i64) : i64
// CHECK-DAG: %[[SOURCE_MASK:.*]] = llvm.mlir.constant(281474976710655 : i64) : i64
// CHECK-DAG: %[[ZERO:.*]] = llvm.mlir.constant(0 : i64) : i64
// CHECK: llvm.switch %[[SITE:.*]] : i64, ^[[WIDE:bb[0-9]+]] [
// CHECK-NEXT: ] {native.state_bases_per_iteration}
// CHECK: ^[[WIDE]]:
// CHECK-NEXT: %[[CHUNKED:.*]] = llvm.icmp "slt" %[[SITE]], %[[ZERO]] : i64
// CHECK-NEXT: llvm.cond_br %[[CHUNKED]], ^[[SOURCES:bb[0-9]+]], ^[[INVALID:bb[0-9]+]]
// CHECK-NEXT: ^[[SOURCES]]:
// CHECK-NEXT: %[[SOURCE:.*]] = llvm.and %[[SITE]], %[[SOURCE_MASK]] : i64
// CHECK-NEXT: %[[HIGH:.*]] = llvm.lshr %[[SITE]], %[[CHUNK_SHIFT]] : i64
// CHECK-NEXT: %[[CHUNK:.*]] = llvm.and %[[HIGH]], %[[CHUNK_MASK]] : i64
// CHECK-NEXT: llvm.switch %[[SOURCE]] : i64, ^[[INVALID]] [
// CHECK-NEXT: 2: ^[[SOURCE2:bb[0-9]+]],
// CHECK: ^[[SOURCE2]]:
// CHECK-NEXT: llvm.switch %[[CHUNK]] : i64, ^[[INVALID]] [
// CHECK-NEXT: 0: ^bb{{[0-9]+}},
// CHECK-NEXT: 1: ^bb{{[0-9]+}}
// CHECK-NEXT: ]
// CHECK: llvm.call @talos_rt_v1_static_nba_commit_ordered(

module native_tier1_partial_wide_payload_nba_ordered;
  logic clk = 0;
  logic [127:0] wide = 0;
  int low_edges = 0;
  int high_edges = 0;
  logic [31:0] mix [0:2];

  always #5 clk = ~clk;
  always @(posedge wide[0]) low_edges = low_edges + 1;
  always @(posedge wide[100]) high_edges = high_edges + 1;
  assign mix[0] = wide[127:96] ^ wide[31:0];
  for (genvar g = 0; g < 2; g++) begin : chain
    assign mix[g + 1] = (mix[g] << 1) ^ (mix[g] >> 3) ^ (32'h9e3779b9 + g);
  end

  always @(posedge clk) begin
    wide <= (128'h1 << 100) | 128'h1;
    wide <= {wide[127:120] + 8'd1, 120'h0};
  end

  initial begin
    automatic string message;
    message = "ordered";
    #36;
    $display("%s top=%0d low_edges=%0d high_edges=%0d mix=%h", message,
             wide[127:120], low_edges, high_edges, mix[2]);
    $finish;
  end
endmodule

