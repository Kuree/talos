// RUN: talos --vpi=full --execution-tier=native %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos --vpi=full --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// IEEE 1800-2023 38.32: under --vpi=full every gate below may have its delays
// written, so each reads them from delay cells: zero-delay gates in a chain,
// a delayed gate, and a delayed gate driving a net with its own delay (28.16).
// The design starts and simulates in both tiers as it does without VPI.
`timescale 1ns / 1ns
module top;
  reg a = 0, b = 0;
  wire y0, y1, y2;
  wire #5 o;
  nand n0(y0, a, b);
  xor x1(y1, y0, a);
  nand #1 n2(y2, a, b);
  buf #(10, 10) g(o, a);
  initial begin
    #5 a = 1;
    #1 $display("%0t %b %b %b", $time, y0, y1, y2);
    #4 b = 1;
    #2 $display("%0t %b %b %b", $time, y0, y1, y2);
    // The rise of `a` at 5 reaches `o` after the gate's 10 and the net's 5.
    #20 $display("%0t %b", $time, o);
    $finish;
  end
endmodule

// CHECK: 6 1 0 1
// CHECK-NEXT: 12 0 1 0
// CHECK-NEXT: 32 1
