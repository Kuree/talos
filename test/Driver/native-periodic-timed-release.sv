// RUN: talos -O3 --vpi=off %s -o %t
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t > %t.out 2>&1
// RUN: FileCheck %s < %t.out
// RUN: %t +cycles=0 | FileCheck %s --check-prefix=ZERO
// RUN: talos -O3 --vpi=off -DLATER %s -o %t.later
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.later > %t.later.out 2>&1
// RUN: FileCheck %s --check-prefix=LATER < %t.later.out

// The scheduler publishes the blocking release at 12. The resumed initial
// sets its deadline from that slot. A zero delay stays in the slot, while
// the positive delay includes the NBA updates at 15 through 645
// (IEEE 1800-2023 4.4.2.3-4, 4.5, 9.4.1-3).
module top;
  bit clk, reset = 1;
  int n, cycles = 64;
  always #5 clk = !clk;
  always_ff @(posedge clk) n <= reset ? 0 : n + 1;
  initial #12 reset = 0;
  initial begin
    void'($value$plusargs("cycles=%d", cycles));
    wait (!reset);
    #(10 * cycles);
`ifdef LATER
    // The next NBA wakes this process at 655 (9.4.2). The loop shares
    // the calendar even before this wait is armed.
    @(n);
`endif
    $display("at %0t count %0d", $time, n);
    $finish;
  end
endmodule

// CHECK-DAG: at 652 count 64
// CHECK-DAG: periodic_preparations={{[1-9][0-9]*}} {{.*}}periodic_slot_drains=0
// ZERO: at 12 count 0
// LATER-DAG: at 655 count 65
// LATER-DAG: periodic_slot_drains={{[1-9][0-9]*}}
