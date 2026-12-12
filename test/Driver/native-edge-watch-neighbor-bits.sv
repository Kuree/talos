// RUN: talos -O1 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// Either edge of an event `or` resumes the process, also when the operands are
// neighboring bits of one vector or a vector and its own low bit (IEEE
// 1800-2023 9.4.2, 9.4.2.1). Both bits never change in one time step here.
module top;
  bit [1:0] p;
  int high, pair, mixed, same;
  always #10 p[1] = !p[1];
  initial #5 forever #10 p[0] = !p[0];
  always @(posedge p[1]) high <= high + 1;
  always @(posedge p[0] or posedge p[1]) pair <= pair + 1;
  always @(negedge p[0] or posedge p[1]) mixed <= mixed + 1;
  always @(posedge p or posedge p[0] or negedge p[0]) same <= same + 1;
  initial #102 $finish(0);
  // CHECK: high=5 pair=10 mixed=9 same=9
  final $display("high=%0d pair=%0d mixed=%0d same=%0d", high, pair, mixed, same);
endmodule
