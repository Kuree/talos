// RUN: talos -O3 --vpi=off %s -o %t
// RUN: %t | FileCheck %s --match-full-lines

module top;
  typedef struct {real r, s; bit valid;} pair;
  pair q;
  bit a = 1;
  int both, stale;
  assign #3 q = '{a ? 1.0 : 0.0, a ? 0.0 : 1.0, a};
  always @(posedge ((q.r == 1.0) && (q.s == 1.0))) both++;
  always @(posedge ((q.r == 1.0) && !q.valid)) stale++;
  initial begin
    #1 $display("early %0f %b", q.r, q.valid);
    #4 a = 0;
    #4 a = 1;
    #5 $display("%0d %0d %0f %0f %b", both, stale, q.r, q.s, q.valid);
  end
endmodule
// CHECK: early 0.000000 0
// CHECK-NEXT: 0 0 1.000000 0.000000 1
