// RUN: talos -O3 --vpi=off %s -o %t
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t 2>&1 | FileCheck %s

// A task resumes in Inactive before this edge's NBA. Its second delay
// expires between edges. The parent's disable fork cancels the timeout
// while the clock loop still owns the following edges (IEEE 1800-2023
// 4.4.2.3-4, 9.4.1, 9.6.3). Only the call to sample() samples the group
// (19.8).
module top;
  bit clk;
  int cycles, delay = 100;
  int bank[16];
  initial forever #5 clk = !clk;
  always @(posedge clk) cycles <= cycles + 1;
  for (genvar i = 0; i < 16; i++)
    always_ff @(posedge clk) bank[i] <= bank[i] + i;

  covergroup group_t with function sample(int n);
    count: coverpoint n { bins third = {3}; }
  endgroup
  group_t cov = new();
  // No instance registers this event (19.3).
  covergroup unused @(posedge clk);
    count: coverpoint cycles;
  endgroup

  task automatic sample_after(int zero, int pause);
    repeat (3) @(posedge clk);
    #zero;
    $display("inactive %0t %0d", $time, cycles);
    #pause;
    cov.sample(cycles);
    $display("between %0t %0d", $time, cycles);
  endtask

  initial begin
    void'($value$plusargs("delay=%d", delay));
    fork
      sample_after(delay % 10, delay / 50);
      begin
        #delay;
        $fatal(1, "expired");
      end
    join_any
    disable fork;
    repeat (10) @(negedge clk);
    $display("done %0t %0d %0d %0.0f", $time, cycles, bank[3],
             cov.get_inst_coverage());
    $finish;
  end
endmodule

// CHECK: inactive 25 2
// CHECK-NEXT: between 27 3
// CHECK-NEXT: done 120 12 36 100
// CHECK: periodic_slot_drains={{2[0-9]}}
