// RUN: talos -O3 --two-state --vpi=off %s -o %t
// RUN: %t +stop=86 | FileCheck %s

// Compiled code writes a bit that it selects at run time, so it may write
// the bit that the assertion's clocking event watches. Bit 1 changes at 15,
// 35, 55 and 75, and rises at 15 and 55 (IEEE 1800-2023 9.4.2,
// lrm-2023.txt:14750). The Inactive cut would allow an exclusive clock loop.
module top;
  bit clk;
  bit [3:0] picked;
  int count, hits, stop;
  always #5 clk = !clk;
  always @(posedge clk) count <= count + 1;
  always @(posedge clk) picked[count & 1] = !picked[count & 1];
  assert property (@(posedge picked[1]) count >= 0) hits++;
  initial begin
    if (!$value$plusargs("stop=%d", stop)) stop = 86;
    #(stop);
    #0 $finish(0);
  end
  final $display("count=%0d hits=%0d picked=%b", count, hits, picked);
endmodule

// CHECK: count=9 hits=2 picked=0001
