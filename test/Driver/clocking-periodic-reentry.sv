// RUN: talos -O3 --vpi=off %s -o %t
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t 2> %t.diag | FileCheck %s
// RUN: FileCheck %s --check-prefix=LOOP < %t.diag

// #0 leaves the block event pending in Observed (IEEE 1800-2023 14.10,
// 14.11). Each #1 returns the calendar before the next edge. Once the
// tracker is installed, keep the clock on that calendar.
// CHECK: done 76 8
// LOOP: talos-periodic-reject=clocking-tracker
// LOOP: periodic_preparations=1 periodic_clocks_high_water=1

module top;
  bit c;
  always #5 c = ~c;
  int n;
  always @(posedge c) n <= n + 1;
  default clocking cb @(posedge c); endclocking
  initial begin
    #2;
    repeat (8) begin
      @(posedge c);
      #0 ##0;
      #1;
    end
    $display("done %0d %0d", $time, n);
    $finish(0);
  end
  initial #90 $finish(0);
endmodule
