// RUN: talos -O3 %s -o %t
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t > %t.out 2> %t.err
// RUN: FileCheck %s --check-prefix=F < %t.out
// RUN: FileCheck %s --check-prefix=M < %t.out
// RUN: FileCheck %s --check-prefix=DIAG < %t.err

// IEEE 1800-2023 21.3.2: an $fmonitor reports like a $monitor (21.2.3), at
// the end of a time step in which one of its arguments other than $time
// changed, next to the $monitor and unaffected by $monitoroff. The runtime
// compares the arguments of both once per slot, in its Postponed pass, so the
// generated periodic loop keeps the clock.
module top;
  logic clk = 0;
  logic [7:0] a = 0;
  logic [7:0] b = 3;
  always #5 clk = ~clk;
  always_ff @(posedge clk) a <= a + 1;
  initial begin
    $fmonitor(32'h8000_0001, "F t=%0t a=%0d", $time, a[7:1]);
    $monitor("M t=%0t b=%0d", $time, b);
    #47 b = 9;
    #20 $monitoroff;
    #10 b = 4;
    #20 $monitoron;
    #30 $finish;
  end
endmodule

// F: F t=0 a=0
// F: F t=15 a=1
// F: F t=35 a=2
// F: F t=55 a=3
// F: F t=75 a=4
// F: F t=95 a=5
// F: F t=115 a=6
// F-NOT: F t=

// M: M t=0 b=3
// M: M t=47 b=9
// M: M t=97 b=4
// M-NOT: M t=

// The loop kept the clock: it is prepared once per runtime deadline and per
// monitor report, never left to the generic scheduler.
// DIAG: talos-signal-diagnostics {{.*}} periodic_preparations=11 periodic_clocks
