// RUN: talos -emit-talos %s | talos-opt --test-talos-native-backend='scheduler=auto sim-opt-level=3 timing=true' -o %t.mlir 2> %t.trace
// RUN: FileCheck %s --check-prefix=TRACE --implicit-check-not=operation=simulation.random.legacy --implicit-check-not=operation=simulation.random.distribution --implicit-check-not=operation=simulation.random.next --implicit-check-not=operation=simulation.random.bounded --implicit-check-not=operation=simulation.random.seed < %t.trace
// RUN: FileCheck %s < %t.mlir

// $random and $dist_* run Annex N on a global or explicit seed (IEEE 1800-2023
// 20.14) and name no thread, so they stay in the generated eval body, in
// statement order (4.6(a)). $urandom, $urandom_range, and $urandom(seed) also
// run in generated code, bound directly to their actor's stream (18.13.3,
// 18.14.1, 18.14.2). std::randomize, shuffle, and process::self() still need
// the runtime. The two operations guarded by a process handle need a
// checkpoint only when the handle is nonnull.
module eval_random_streams;
  logic clk = 0;
  int first, second, seed = 7, ranged_seed = 9, uniform, seeded, thread, ranged;
  int restarted, randomized, shuffled[2] = '{1, 2};
  process holder;
  string state;
  always #5 clk = ~clk;

  always_ff @(posedge clk) begin
    first = $random;
    second = $random;
  end
  always_ff @(posedge clk) seeded <= $random(seed);
  always_ff @(posedge clk) uniform <= $dist_uniform(ranged_seed, 0, 100);

  always_ff @(posedge clk) thread <= $urandom;
  always_ff @(posedge clk) ranged <= $urandom_range(7);
  always_ff @(posedge clk) restarted <= $urandom(254);
  always_ff @(posedge clk) void'(std::randomize(randomized));
  // TRACE-DAG: reason=runtime-state-access operation=simulation.random.state source=loc("{{.*}}":[[# @LINE - 1]]:
  always @(posedge clk) shuffled.shuffle();
  // The trace names the first runtime access: the temporary container shuffle
  // builds is a managed value too (its random stream is checked above).
  // TRACE-DAG: reason=runtime-state-access operation=simulation.container.create source=loc("{{.*}}":[[# @LINE - 3]]:
  always @(posedge clk) holder = process::self();
  // TRACE-DAG: reason=runtime-state-access operation=simulation.process.current source=loc("{{.*}}":[[# @LINE - 1]]:
  always @(negedge clk) if (holder != null) state = holder.get_randstate();
  always @(negedge clk) if (holder != null) holder.srandom(55);
endmodule

// Global/explicit-seed draws, process-local $urandom/$urandom_range/$urandom(seed),
// and the two guarded bodies have direct paths. Only the three remaining
// runtime operations stay checkpoints.
// TRACE: talos eval executor inventory: tier1=7 tier2=0 runtime_checkpoints=3

// CHECK-LABEL: llvm.func @unit_5.__talos_eval_body_0.__talos_two_state_0(
// Neither result is read, yet each call still advances the global stream.
// CHECK-COUNT-2: llvm.call @talos_rt_v1_random_legacy(%arg0,
// CHECK: llvm.return
// CHECK-LABEL: llvm.func @unit_8.__talos_eval_body_0.__talos_two_state_0(
// CHECK: llvm.call @talos_rt_v1_random_actor_next(%arg0,
// CHECK-LABEL: llvm.func @unit_9.__talos_eval_body_0.__talos_two_state_0(
// CHECK: llvm.call @talos_rt_v1_random_actor_bounded(%arg0,
// CHECK-LABEL: llvm.func @unit_10.__talos_eval_body_0.__talos_two_state_0(
// CHECK: llvm.call @talos_rt_v1_random_actor_seed(%arg0,
// CHECK: llvm.call @talos_rt_v1_random_actor_next(%arg0,
// CHECK-LABEL: llvm.func @unit_14.__talos_eval_body_0.__talos_two_state_0(
// CHECK-SAME: schedule.process_checkpoint
// CHECK: llvm.func @unit_14.__talos_eval_body_0.__talos_checkpoint_path
// CHECK-LABEL: llvm.func @unit_15.__talos_eval_body_0.__talos_two_state_0(
// CHECK-SAME: schedule.process_checkpoint
// CHECK: llvm.func @unit_15.__talos_eval_body_0.__talos_checkpoint_path
// CHECK-LABEL: llvm.func @__talos_fused_0_0.__talos_eval_body_0.__talos_two_state_0(
// CHECK-COUNT-2: llvm.call @talos_rt_v1_random_distribution(%arg0,
