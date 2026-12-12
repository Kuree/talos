// RUN: talos -O1 --vpi=off --native-scheduler=eval %s -o %t
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t > %t.out 2> %t.err
// RUN: FileCheck %s < %t.out
// RUN: FileCheck %s --check-prefix=DIAG < %t.err

// All the actors have native frames, but the program waits on a forwarded
// clock in Reactive. Share the loop from the first edge and honor the two
// non-edge deadlines, including the last one beyond the bootstrap limit.
// DIAG-NOT: talos-periodic-bootstrap
// DIAG: $finish: {{.*}} simulation time 50007
// DIAG: periodic_preparations=1 periodic_clocks_high_water=1 periodic_slot_drains=10003
// CHECK: 7 edges=1 hits=1
// CHECK-NEXT: 50007 edges=5001 hits=5001

module top;
  logic clk = 0;
  int edges = 0, hits = 0;
  always #5 clk = ~clk;
  always @(posedge clk) edges++;
  p u(clk);
  initial begin
    #7 $display("%0t edges=%0d hits=%0d", $time, edges, hits);
    #50000 $display("%0t edges=%0d hits=%0d", $time, edges, hits);
    $finish;
  end
endmodule

program p(input logic clk);
  initial forever @(posedge clk) top.hits++;
endprogram
