// RUN: %talos -O3 --vpi=off --explain-scheduler %s -o %t 2>&1 | FileCheck %s --allow-empty --check-prefix=PLAN
// RUN: %talos -O3 --vpi=off --native-scheduler=generic %s -o %t.gen && %t.gen | FileCheck %s --check-prefix=FRAME
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t 2>&1 | FileCheck %s --check-prefix=CLOCK
// RUN: %talos -O3 --vpi=read --debug-check-wakeups %s -o %t.check && %t.check | FileCheck %s --check-prefix=EDGE
// RUN: %talos -O3 --vpi=off -DCLOCK_FIRST %s -o %t.first
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.first 2>&1 | FileCheck %s --check-prefix=CLOCK

// Returning from a task or joining its branch can rearm an event control
// in the clock source's time slot (IEEE 1800-2023 9.3.2, 9.4.2, 13.3).
// Both Active orders are legal (4.7). Here the generic scheduler resumes
// the frames first. The shared loop takes the clock first, so neither
// caller catches the edge on which it returns. It drains all 20 edges,
// five intervening #2 deadlines and the final slot.
// PLAN-NOT: no fast clock loop
// FRAME: n=10 entered=10 done=9 calls=10 data=65
// CLOCK-DAG: periodic_preparations=1 periodic_clocks_high_water=1
// CLOCK-DAG: periodic_slot_drains=26
// CLOCK-DAG: n=10 entered=5 done=5 calls=5 data=65
// EDGE: n=10 entered=5 done=5 calls=5 data=65
module always_rearm_join;
  bit clk;
  int n, entered, done, calls;
  int data[8];

`ifdef CLOCK_FIRST
  always #5 clk = ~clk;
`endif
  task automatic pause_cycle;
    #10;
  endtask
  for (genvar i = 0; i < 8; ++i)
    always_ff @(posedge clk) data[i] <= data[i] + n + i;
  always @(posedge clk) n <= n + 1;
  always @(posedge clk) begin
    entered++;
    fork
      #2;
      pause_cycle();
    join
    done++;
  end
  always @(posedge clk) begin
    calls++;
    pause_cycle();
  end
`ifndef CLOCK_FIRST
  always #5 clk = ~clk;
`endif
  initial begin
    #101 $display("n=%0d entered=%0d done=%0d calls=%0d data=%0d",
                  n, entered, done, calls, data[2]);
    $finish;
  end
endmodule
