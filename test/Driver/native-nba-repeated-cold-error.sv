// RUN: talos -O3 --clocked-kernels=immediate --vpi=off --mlir-timing %s -o %t.auto 2> %t.plan
// RUN: FileCheck %s --check-prefix=PLAN < %t.plan
// RUN: not %t.auto > %t.auto.out 2> %t.auto.err
// RUN: talos -O0 --native-scheduler=generic --vpi=off %s -o %t.generic
// RUN: not %t.generic > %t.generic.out 2> %t.generic.err
// RUN: diff -u %t.generic.out %t.auto.out && FileCheck %s < %t.auto.out
// RUN: diff -u %t.generic.err %t.auto.err && FileCheck %s --check-prefix=ERROR < %t.auto.err

module native_nba_repeated_cold_error;
  bit clk;
  int tick, source = 3, before_error, after_error, previous_tick, lane[16];
  always #5 clk = ~clk;
  always @(posedge clk) begin
    before_error <= source;
    if (tick == 1) $error("first diagnostic");
    source = source + 1;
    if (tick == 2) $error("second diagnostic");
    after_error <= source;
    tick <= tick + 1;
  end
  for (genvar i = 0; i < 16; ++i)
    always @(posedge clk) lane[i] <= lane[i] + i + 1;
  always @(posedge clk) begin
    fork previous_tick <= tick; join_none
  end
  initial begin
    repeat (4) begin
      @(negedge clk);
      $display("tick=%0d source=%0d before=%0d after=%0d prior=%0d lane=%0d",
               tick, source, before_error, after_error, previous_tick, lane[15]);
    end
    $finish;
  end
endmodule

// Each $error returns to the same process. The intervening blocking update
// distinguishes the two NBA captures (LRM 4.6, 4.9.4, 20.10).
// PLAN: pending external cut: talos_rt_v1_scheduler_error sites={{([2-9]|[1-9][0-9]+)$}}
// PLAN: eval local pending roots: {{[1-9][0-9]*}}
// CHECK: tick=1 source=4 before=3 after=4 prior=0 lane=16
// CHECK-NEXT: tick=2 source=5 before=4 after=5 prior=1 lane=32
// CHECK-NEXT: tick=3 source=6 before=5 after=6 prior=2 lane=48
// CHECK-NEXT: tick=4 source=7 before=6 after=7 prior=3 lane=64
// ERROR: simulation time 15: first diagnostic
// ERROR-NEXT: {{.*}}simulation time 25: second diagnostic
