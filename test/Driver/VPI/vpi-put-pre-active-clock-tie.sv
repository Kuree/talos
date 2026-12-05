// REQUIRES: native-elf
// RUN: %target_clang -fPIC -shared -nostdlib %S/Inputs/vpi-put-pre-active-clock.c -I%resource_dir/include -o %t.so
// RUN: talos -O1 --vpi=full --native-scheduler=eval %s %t.so -o %t
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t 2> %t.diag | FileCheck %s
// RUN: FileCheck %s --check-prefix=DIAG < %t.diag

// vpi-put-pre-active-clock-calendar.sv on a design whose generated clock
// loop does not share the runtime's calendar: it hands the slot of each time
// callback, which ties with a clock edge, back to the runtime. The runtime
// runs the callback (Pre-Active, IEEE 1800-2023 Table 4-1,
// lrm-2023.txt:4026-4032) and its zero-delay vpiInertialDelay put of vclk
// (38.34, lrm-2023.txt:73558-73559) lands at the Pre-NBA point (4.4.3.3,
// lrm-2023.txt:3629), after the coincident edge of clk has scheduled its NBA
// update of r: each rising edge of vclk records the old r. The bytecode twin
// is vpi-put-pre-active-clock-tie-bytecode.test.
// CHECK: final r=6 n=6 q='{0, 1, 2, 3, 4, 5}

// The puts take no observation lease, so the generated coordinator runs
// each edge (a lease per put would make the runtime run every toggle's slot
// itself, eval_dispatches=0).
// DIAG: eval_dispatches=10 periodic_preparations=

module top;
  timeunit 1ns; timeprecision 1ns;
  bit clk, vclk;
  logic [7:0] r = 0;
  logic [7:0] q[6];
  int n = 0;
  always #5 clk = !clk;
  always_ff @(posedge clk) r <= r + 8'd1;
  always_ff @(posedge vclk) begin
    q[n] <= r;
    n <= n + 1;
  end
  initial #62 $finish;
  final $display("final r=%0d n=%0d q=%p", r, n, q);
endmodule
