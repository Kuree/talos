// RUN: talos -O3 --vpi=off %s -o %t
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 TALOS_RT_CHECK_QUIET=1 %t 2>&1 | FileCheck %s
// RUN: talos -O3 --vpi=off -DCLOCK_FIRST %s -o %t.clock
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.clock 2>&1 | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic --vpi=off %s -o %t.generic
// RUN: %t.generic | FileCheck %s --check-prefix=CHILD

// The clock and a fork child are both due at 25. The shared loop takes
// the clock first in either source order. The generic scheduler can run
// the child first. Both orders must read cycles before the NBA update
// (IEEE 1800-2023 4.5, 4.7, 9.4.1-2).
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
// CHILD-NEXT: end 80 8 24
// CHECK: edge 0
// CHECK-NEXT: deadline 25 1 2
// CHECK-NEXT: end 80 8 24
// CHECK: periodic_preparations=1 periodic_clocks_high_water=1
// CHECK-SAME: periodic_slot_drains={{1[0-9]}}
