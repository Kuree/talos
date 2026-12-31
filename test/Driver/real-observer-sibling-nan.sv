// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t.chk
// RUN: %t.chk | FileCheck %s

// Re-evaluating an expression with the same NaN bits is quiet (9.4.2).
module top;
  typedef struct {
    real r;
    int s;
  } Pair;

  Pair q;
  Pair nb;
  int blocking_hits = 0;
  int nba_hits = 0;

  always @(q.r + 0.0) blocking_hits++;
  always @(nb.r + 0.0) nba_hits++;

  initial begin
    #1 q.r = $bitstoreal(64'h7ff8_0000_0000_0012);
    nb.r <= $bitstoreal(64'h7ff8_0000_0000_0012);
    #1 q.s = 3;
    nb.s <= 3;
    #1 $display("after_sibling %0d %0d", blocking_hits, nba_hits);
    // CHECK: after_sibling 1 1
    q.r = $bitstoreal(64'h7ff8_0000_0000_0012);
    nb.r <= $bitstoreal(64'h7ff8_0000_0000_0012);
    #1 $display("after_repeat_nan %0d %0d", blocking_hits, nba_hits);
    // CHECK: after_repeat_nan 1 1
  end
endmodule
