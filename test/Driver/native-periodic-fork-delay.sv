// RUN: talos -O3 --vpi=off %s -o %t
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t 2>&1 | FileCheck %s --check-prefix=CHILD --check-prefix=CHECK
// RUN: talos -O3 --vpi=off -DCLOCK_FIRST %s -o %t.clock
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.clock 2>&1 | FileCheck %s --check-prefix=CLOCK --check-prefix=CHECK

// The clock and a fork child are both due at 25. Preserve the runtime's
// Active order in both arrangements, including the process the edge wakes
// (IEEE 1800-2023 4.5, 4.7, 9.4.1-2). A successful preparation can precede
// the first delay, so check that the loop drains slots after the tie too.
module top;
  bit clk;
  int cycles, value, delay = 25;
  int bank[16];
`ifdef CLOCK_FIRST
  always #5 clk = !clk;
`endif
  for (genvar i = 0; i < 16; i++)
    always_ff @(posedge clk) bank[i] <= bank[i] + i;
  always @(posedge clk) cycles <= cycles + 1;
  always @(posedge clk)
    if ($time == 25) $display("edge %0d", value);

  initial begin
    void'($value$plusargs("delay=%d", delay));
    fork
      begin
        #delay;
        $display("deadline %0t %0d %0d", $time, clk, cycles);
        value = 9;
      end
      begin
        repeat (8) @(posedge clk);
      end
    join
    @(negedge clk);
    $display("end %0t %0d %0d", $time, cycles, bank[3]);
    $finish;
  end
`ifndef CLOCK_FIRST
  always #5 clk = !clk;
`endif
endmodule

// CHILD: deadline 25 0 2
// CHILD-NEXT: edge 9
// CLOCK: edge 0
// CLOCK-NEXT: deadline 25 1 2
// CHECK-NEXT: end 80 8 24
// CHECK: periodic_slot_drains={{1[0-9]}}
