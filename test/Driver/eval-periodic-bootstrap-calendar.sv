// RUN: talos -O1 --vpi=off --native-scheduler=eval %s -o %t
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t > %t.out 2> %t.err
// RUN: FileCheck %s < %t.out
// RUN: FileCheck %s --check-prefix=DIAG < %t.err
// RUN: talos -O1 --vpi=off --native-scheduler=eval --debug-check-wakeups %s -o %t.checked
// RUN: %t.checked | FileCheck %s

// The intervening #0 at time 7 requires Inactive arbitration. This keeps
// the test on the exclusive bootstrap path. The companion test
// eval-periodic-reactive-calendar.sv covers the same clock without that cut.
// The program's event control on clk resumes in the Reactive region (IEEE
// 1800-2023 24.3.1), so its waiter stays runtime-owned. Before the generated
// loop owns the clock, the runtime steps the clock edges itself until that
// waiter ends, here never; the program's initial never ends, so no implicit
// $finish (24.3) ends the run either. Time still advances to the next
// nonempty time slot (4.4, 4.5): the delay due at 7 runs at 7, between the
// edges at 5 and 10. After its step limit the runtime scheduler takes the
// calendar back and must keep waking the clock: 5001 rising edges by 50007.
// --debug-check-wakeups checks those edges, too, and accepts that the process
// that forwards the clock to the port slept while the runtime wrote its copy.
// DIAG: talos-periodic-bootstrap=fanout
// DIAG: talos-periodic-reject=fanout-bootstrap
// DIAG: $finish: {{.*}} simulation time 50007
// CHECK: 7 edges=1 hits=1
// CHECK-NEXT: 50007 edges=5001 hits=5001

module top;
  logic clk = 0;
  int edges = 0, hits = 0;
  always #5 clk = ~clk;
  always @(posedge clk) edges++;
  p u(clk);
  initial begin
    #7;
    #0 $display("%0t edges=%0d hits=%0d", $time, edges, hits);
    #50000 $display("%0t edges=%0d hits=%0d", $time, edges, hits);
    $finish;
  end
endmodule

program p(input logic clk);
  initial forever @(posedge clk) top.hits++;
endprogram
