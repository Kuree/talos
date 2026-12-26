// RUN: talos -O0 --vpi=off %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --vpi=off --native-scheduler=eval --debug-check-wakeups %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --vpi=off -DHOLD %s -o %t && %t | FileCheck %s --check-prefix=HELD

// The first edge reaches both the clock and its port copy. After #0 their
// block events are still to come in Observed (IEEE 1800-2023 4.4.2.3, 14.10).
// Both waits finish at 5. Only the subsequent ##1 waits until 15 (14.11).
// CHECK-DAG: clock 5
// CHECK-DAG: port 5 1
// CHECK: next 15 0
// A force masks the toggle at 5. Release leaves the variable at zero until
// the next procedural assignment (10.6.2).
// HELD-DAG: clock 10
// HELD-DAG: port 10 1
// HELD: next 20 0

module child(input bit c);
  bit d;
  always @(posedge c) d = ~d;
  default clocking cb @(posedge c); endclocking
  initial begin
    @(posedge c);
    #0 ##0;
    $display("port %0t %b", $time, d);
    ##1;
    $display("next %0t %b", $time, d);
  end
endmodule

module top;
  bit c;
  always #5 c = ~c;
`ifdef HOLD
  initial begin
    #2 force c = 0;
    #5 release c;
  end
`endif
  child u(c);
  clocking cb @(posedge c); endclocking
  initial begin
    @(posedge c);
    #0 @(cb);
    $display("clock %0t", $time);
  end
  initial #40 $finish(0);
endmodule
