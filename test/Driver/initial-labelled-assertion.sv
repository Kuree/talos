// RUN: talos -O3 %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// An assertion that is the only statement of an initial procedure makes one
// attempt, at the first tick of its clock (IEEE 1800-2023 16.14.6), also with
// a label or in a named block.

module top;
  logic clock = 0, other = 0, a = 1, b = 1, off = 0;
  int pass[5], fail[5];
  always #5 clock = ~clock;
  always #7 other = ~other;
  initial assert property (@(posedge clock) disable iff (off) a |=> b)
    pass[0]++; else fail[0]++;
  initial labelled: assert property (@(posedge clock) disable iff (off) a |=> b)
    pass[1]++; else fail[1]++;
  initial begin : named
    inner: assert property (@(posedge clock) disable iff (off) a |=> !b)
      pass[2]++; else fail[2]++;
  end
  initial two: assert property (@(posedge clock) a |=> @(posedge other) b)
    pass[3]++; else fail[3]++;
  initial kept: assert property (@(posedge clock) a) pass[4]++; else fail[4]++;
  initial begin
    #40 foreach (pass[i]) $display("%0d %0d %0d", i, pass[i], fail[i]);
    $finish(0);
  end
  // CHECK: 0 1 0
  // CHECK-NEXT: 1 1 0
  // CHECK-NEXT: 2 0 1
  // CHECK-NEXT: 3 1 0
  // CHECK-NEXT: 4 1 0
endmodule
