// RUN: %target_clang %target_pic -c %S/Inputs/sampled-history-writes.c -I%resource_dir/include -o %t.o
// RUN: talos --vpi=full -O3 %s %t.o -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --vpi=full -O1 --native-scheduler=generic %s %t.o -o %t.generic
// RUN: %t.generic | FileCheck %s
// RUN: talos --vpi=full --execution-tier=bytecode %s %t.o -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// A VPI client writes a variable that the design only initializes, and one that
// only a history reads (IEEE 1800-2023 38.34). The first $past after a write is
// still the value from before it, and a write during the time step of an edge
// does not count for that edge (16.5.1, 16.9.3).
`timescale 1ns/1ns
module top;
  import "DPI-C" context function void put_after(string name, int value,
                                                 int delay, int reason);
  import "DPI-C" context function void put_at_change(string clock, string name,
                                                     int value, int changes);
  localparam int AtStartOfSimTime = 5, ReadWriteSynch = 6, AfterDelay = 9;
  bit clk;
  always #5 clk = !clk;  // rises at 5, 15, 25, ...
  default clocking @(posedge clk); endclocking

  int a = 7;
  int b = 3;
  int past, past2, sampled, both;
  function automatic int past_a();
    return $past(a);
  endfunction
  always_comb past = past_a();
  assign past2 = $past(b, 2);
  always_comb sampled = $sampled(a);
  always @(posedge clk) both = 100 * $past(a) + $sampled(a);

  initial begin
    put_after("top.a", 11, 2, AfterDelay);         // before the first edge
    put_after("top.b", 21, 12, AfterDelay);        // between two edges
    put_after("top.a", 12, 25, AtStartOfSimTime);  // at an edge
    put_after("top.a", 13, 45, ReadWriteSynch);
    put_at_change("top.clk", "top.b", 22, 9);      // the edge at 45
    #3;
    repeat (7) begin
      #5 $strobe("%0t: %0d %0d %0d %0d", $time, past, past2, sampled, both);
      #5;
    end
    $finish(0);
  end
  // Samples of a at 5, 15, ...: 11 11 11 12 12 13 13; of b: 3 21 21 21 21 22 22.
  // CHECK: 8: 11 3 11 711
  // CHECK-NEXT: 18: 11 3 11 1111
  // CHECK-NEXT: 28: 11 21 12 1111
  // CHECK-NEXT: 38: 12 21 12 1112
  // CHECK-NEXT: 48: 12 21 13 1212
  // CHECK-NEXT: 58: 13 21 13 1213
  // CHECK-NEXT: 68: 13 22 13 1313
endmodule
