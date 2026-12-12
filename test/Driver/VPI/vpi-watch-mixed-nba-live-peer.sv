// REQUIRES: native-elf
// XFAIL: *
// The runtime can drain pair before the earlier private trip records.
// Remove XFAIL when both queues share NBA execution order (4.6(b),
// lrm-2023.txt:3833).
// RUN: %split-file %S/vpi-watch-staged-nba-live-peer.sv %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O1 --vpi=read --execution-tier=native --native-scheduler=eval %s %t/plugin.so -o %t/sim
// RUN: %t/sim +index=0 | FileCheck %s
//
// Both trip assignments precede the event that wakes the pair writer
// (IEEE 1800-2023 4.5 and 4.6, lrm-2023.txt:3797-3799,3828-3833).
// The runtime must preserve their order with the later pair NBA even
// though the client first watches pair in the first trip callback.
//
// CHECK: registered t=15
// CHECK-NEXT: trip=001 pair=000 t=15
// CHECK-NEXT: trip=000 pair=000 t=15
// CHECK-NEXT: pair=010 t=15
// CHECK-NEXT: final trip=000 pair=010
// CHECK-NOT: {{.}}

module top;
  timeunit 1ns; timeprecision 1ns;
  bit clk, armed, go, trigger;
  int unsigned index;
  logic [2:0] trip = '0, pair = '0;
  initial begin
    void'($value$plusargs("index=%d", index));
    #11 armed = 1;
  end
  initial repeat (4) #5 clk = !clk;
  always @(posedge clk) if (armed) begin
    trip[index[0]] <= 1'b1;
    trip[index[0]] <= 1'b0;
    go = 1;
  end
  always @(posedge go) begin
    trigger = 1;
    pair <= 2;
  end
  initial #22 $finish;
  final $display("final trip=%b pair=%b", trip, pair);
endmodule
