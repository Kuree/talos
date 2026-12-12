// RUN: talos -O3 --two-state --vpi=off %s -o %t
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t +stop=36 > %t.out 2> %t.diag
// RUN: FileCheck %s < %t.out
// RUN: FileCheck %s --check-prefix=DIAG < %t.diag
// RUN: %t +stop=0 | FileCheck %s --check-prefix=ZERO

// The monitor samples before the NBA. Its action sees the updated counter
// and the next edge consumes the action's write. A startup deadline of zero
// must finish before the first edge.
module top;
  bit clk;
  int count, result, seen, stop;
  always #5 clk = !clk;
  always @(posedge clk) count <= count + 1;
  always @(posedge clk) seen <= result;
  assert property (@(posedge clk) count != 2)
    result = count;
  else
    result = 100 + count;
  initial begin
    if (!$value$plusargs("stop=%d", stop)) stop = 36;
    #(stop) $finish(0);
  end
  final $display("t=%0t count=%0d result=%0d seen=%0d", $time, count, result, seen);
endmodule

// CHECK: t=36 count=4 result=4 seen=103
// DIAG-NOT: talos-periodic-bootstrap=subscription
// DIAG: periodic_preparations=1 periodic_clocks_high_water=1 periodic_slot_drains={{[1-9][0-9]*}}
// ZERO: t=0 count=0 result=0 seen=0
