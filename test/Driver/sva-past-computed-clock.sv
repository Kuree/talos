// RUN: talos --std=1800-2023 --vpi=off -O1 -fno-lto %s -o %t
// RUN: %t | FileCheck %s --match-full-lines

// IEEE 1800-2023 9.4.2 and 16.9.3 (lrm-2023.txt:14690–14699,
// 26878–26885) select clock occurrences independently from the history gate.
module top;
  bit clk, enabled = 1, read_clock, qualify = 1, gate = 1;
  int data;
  always @(posedge read_clock)
    $display("computed=%0d direct=%0d iff=%0d gate=%0d both=%0d",
             $past(data, 1, , @(posedge (clk && enabled))),
             $past(data, 1, , @(posedge clk)),
             $past(data, 1, , @(posedge (clk && enabled) iff qualify)),
             $past(data, 1, gate, @(posedge (clk && enabled))),
             $past(data, 1, gate, @(posedge (clk && enabled) iff qualify)));

  initial begin
    #1 data = 11;
    #1 clk = 1;
    #1 enabled = 0; data = 29; qualify = 0;
    #1 enabled = 1;
    #1 read_clock = 1; enabled = 0; data = 41; qualify = 1; gate = 0;
    #1 read_clock = 0; enabled = 1; data = 53;
    #1 enabled = 0;
    #1 read_clock = 1;
    #1 $finish;
  end
endmodule

// The falling computed edge before the final read must not sample 53.
// CHECK: computed=29 direct=11 iff=11 gate=29 both=11
// CHECK-NEXT: computed=41 direct=11 iff=41 gate=29 both=11
