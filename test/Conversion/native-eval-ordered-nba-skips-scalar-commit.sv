// RUN: talos --std=1800-2023 -O3 --vpi=full -emit-llvm %s | FileCheck %s

// Under --vpi=full all NBA updates flow through the ordered NBA queue, so the
// eval NBA barrier skips dead per-root scalar commit loops and the clocked
// shift-register sampler shares a single Preponed snapshot-plane lookup across
// its stages.
// CHECK-NOT: @__talos_eval_nba_commit_accumulators_v1
// CHECK-NOT: define {{.*}}@__talos_aot_static_nba_commit_two_state_v1(
// CHECK-LABEL: define void @"unit_2.$clocked_sample.{{.*}}.__talos_two_state_0"(
// CHECK: call ptr @talos_rt_v1_sampled_plane(
// CHECK-NOT: @talos_rt_v1_sampled_plane(
// CHECK: {{^}$}}

`timescale 1ns/1ns
module top;
  bit c;
  always #2 c = !c;
  int n;
  always @(posedge c) n <= n + 1;
  int y;
  always @(posedge c) y <= $past(n, 16);
  initial begin
    #100;
    $display("%0d", y);
    $finish(0);
  end
endmodule
