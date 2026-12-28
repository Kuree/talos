// RUN: talos --clocked-kernels=immediate -O2 --native-scheduler=auto --mlir-timing %s -o %t.auto 2> %t.auto.timing
// RUN: FileCheck %s --check-prefix=ELIGIBILITY < %t.auto.timing
// RUN: talos --clocked-kernels=immediate -O2 -emit-llvm --native-scheduler=eval %s -o - | FileCheck %s --check-prefix=LLVM
// RUN: %t.auto > %t.auto.out
// RUN: FileCheck %s < %t.auto.out
// RUN: talos --clocked-kernels=immediate -O2 --native-scheduler=eval %s -o %t.eval
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.eval 2> %t.eval.diag | diff -u %t.auto.out -
// RUN: FileCheck %s --check-prefix=DIAG --implicit-check-not=talos-periodic-reject < %t.eval.diag

// Periods 4 and 12 produce coincident edges at time 6, 18, and 30. Both source
// bits share one packed physical root and cross separate port projections;
// this catches alias plans that identify a clock by descriptor but omit its
// packed offset. The shared NBA root makes same-slot process ordering
// observable, while the independent counters catch lost or duplicated edges.
module clock_sink(input bit clock2, input bit clock3, input bit clock2n);
  integer count2 = 0;
  integer count3 = 0;
  integer count2n = 0;
  integer shared = 0;
  integer either = 0;
  always @(posedge clock2) begin
    count2 <= count2 + 1;
    shared <= shared + 1;
  end

  always @(posedge clock3) begin
    count3 <= count3 + 1;
    shared <= shared + 10;
  end

  // This falling edge is phase-aligned with clock2's rising edge. It checks
  // that physical trigger grouping includes edge polarity instead of folding
  // differential clocks by period alone.
  always @(negedge clock2n)
    count2n <= count2n + 1;

  // Coincident publications must enqueue one activation, even though both
  // sensitivity entries match in the same slot.
  always @(posedge clock2 or posedge clock3)
    either <= either + 1;
endmodule

module native_periodic_multiclock;
  bit [1:0] clocks;
  bit clock2n = 1'b1;
  clock_sink sink(.clock2(clocks[0]), .clock3(clocks[1]),
                  .clock2n(clock2n));
  always #2 clocks[0] = ~clocks[0];
  always #6 clocks[1] = ~clocks[1];
  always #2 clock2n = ~clock2n;

  // Exercise resumable Tier-3 work between physical edges. The saved clocks
  // must retain absolute phases 6 and 6 when run_until resumes at time 5.
  initial begin
    #5;
    $display("offedge count2=%0d count3=%0d", sink.count2, sink.count3);
  end

  // Land a Tier-3 continuation on the exact t=6 edge shared by both clocks.
  // It must be ordered against the two native clock owners with the same
  // region/rank rules as the generic scheduler, without permanently
  // deoptimizing the periodic schedule.
  initial begin
    #6;
    sink.shared = 100;
    $display("coincident preedge shared=%0d", sink.shared);
  end

  initial begin
    #31;
    $display("multiclock count2=%0d count3=%0d count2n=%0d shared=%0d either=%0d",
             sink.count2, sink.count3, sink.count2n, sink.shared, sink.either);
    $finish;
  end
endmodule

// CHECK: offedge count2=1 count3=0
// ELIGIBILITY: talos native eligibility: eligible=1 fully_eligible=1 cost_effective=1 native_cost={{[1-9][0-9]*}} total_cost={{[1-9][0-9]*}}
// CHECK: coincident preedge shared=100
// CHECK: multiclock count2=8 count3=3 count2n=8 shared=35 either=8

// DIAG: talos-signal-diagnostics
// DIAG-SAME: aot_node_executions={{[1-9][0-9]*}}
// DIAG-SAME: aot_fallbacks=0
// DIAG-SAME: periodic_preparations={{[1-9][0-9]*}}
// DIAG-SAME: periodic_clocks_high_water=3

// Clock-copy forwarding changes how many outlined owners remain. Each owner
// still has an independent promotion latch. The generated scanner is a local
// masked-plane check and has no runtime edge. Capture the complete initial
// owner mask so invalidation below must restore the same pending owners.
// LLVM-DAG: @__talos_eval_kernel_promotion_latched_v1 = internal {{.*}}global [{{[1-9][0-9]*}} x i8] zeroinitializer
// LLVM-DAG: @__talos_eval_promotion_pending_mask_v1{{(\.0)?}} = internal {{.*}}global [1 x i64] [i64 [[ALL_OWNERS:[1-9][0-9]*]]]
// LLVM-LABEL: define {{.*}}i1 @__talos_eval_kernel_promotion_scan_v1(
// LLVM-NOT: call {{.*}}@talos_rt_
// LLVM: store i8 1, ptr
// LLVM-LABEL: define {{.*}}i1 @__talos_eval_kernel_promotion_ready_v1(
// LLVM-NOT: call {{.*}}@talos_rt_
// LLVM: getelementptr {{.*}}@__talos_eval_kernel_promotion_latched_v1
// LLVM: load i8, ptr
// LLVM: call {{.*}}@__talos_eval_kernel_promotion_scan_v1

// Promotion invalidation is a cold generated store. It contains no runtime
// edge; the subsequent quiescent coordinator scan selects four- or two-state.
// LLVM may fold the latch-array memset into a scalar zero store.
// LLVM-LABEL: define void @__talos_eval_promotion_invalidate_v1
// LLVM-NOT: call {{.*}}@talos_rt_
// LLVM: store i8 {{.*}}, ptr @__talos_eval_promotion_latched_v1
// LLVM: {{(call void @llvm.memset.*|store i[0-9]+ 0, ptr).*}}@__talos_eval_kernel_promotion_latched_v1
// LLVM: store i64 [[ALL_OWNERS]], ptr @__talos_eval_promotion_pending_mask_v1{{(\.0)?}}
// LLVM: ret void

// The shared dispatcher checks the ready mask against pending owners
// locally and contains no runtime edge on its normal Tier-1/Tier-2 path.
// LLVM-LABEL: define {{.*}}i32 @__talos_eval_dispatch_v1
// LLVM-NOT: call {{.*}}@talos_rt_
// The cold call that counts very many rounds is the only one.
// LLVM: call {{.*}}@talos_rt_v1_scheduler_count_generated_runs
// LLVM-NOT: call {{.*}}@talos_rt_
// LLVM: load i64, ptr @__talos_eval_promotion_pending_mask_v1{{(\.0)?}}
// Selected owners keep their proved direct computation edges.
// LLVM: or i64
// LLVM: and i64
// LLVM: ret i32

// There is one dispatcher; no trusted or hybrid model controller is emitted.
// LLVM-NOT: define {{.*}}@__talos_eval_steady_two_state_coordinator
// LLVM-NOT: define {{.*}}@__talos_eval_fast_coordinator
