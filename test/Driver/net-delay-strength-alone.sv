// RUN: talos -O3 %s -o %t.exe
// RUN: %t.exe | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// A net takes a new strength after its delay also where the value stays. So
// two drivers that change at the same time never show a strength in between
// (IEEE 1800-2023 28.16 gives no rule for a change of the strength alone).
`timescale 1ns/1ns
module top;
  logic v = 1, more = 0;
  wire #5 pair;
  wire #(2, 3) one;
  assign (weak0, strong1) pair = v;
  assign (pull0, pull1) pair = v;
  assign (weak0, weak1) one = v;
  assign (strong0, strong1) one = more ? v : 1'bz;

  initial begin
    $monitor("%0d pair %v", $time, pair);
    #8 v = 0;
    #8 $monitor("%0d one %v", $time, one);
    #4 more = 1;
    #5 v = 1; more = 0;
    #5 more = 1;
    #1 more = 0; // the delay removes this change
    #5 $finish;
  end
endmodule

// CHECK:      0 pair 56X
// CHECK-NEXT: 5 pair St1
// CHECK-NEXT: 13 pair Pu0
// CHECK-NEXT: 16 one We0
// CHECK-NEXT: 23 one St0
// CHECK-NEXT: 27 one We1
// CHECK-NOT: one
