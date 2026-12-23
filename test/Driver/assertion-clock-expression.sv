// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// The clock of a concurrent assertion or a sequence is any event expression:
// an input of a clocking block, which changes when the block samples it, or an
// expression, which is evaluated with current values (IEEE 1800-2023 14.13,
// 16.5.1, 16.7).
module top;
  typedef struct packed { logic p; logic q; } pair;
  logic clk = 0, gate = 0, en = 1;
  pair s = 0;
  int n;
  clocking cb @(posedge clk);
    input gate, s;
  endclocking

  always #5 clk = ~clk;
  always @(posedge clk) n <= n + 1;

  c_input: cover property (@(posedge cb.gate) 1)
    $display("%0t input %0d", $time, $sampled(n));
  c_change: cover property (@(cb.gate) 1) $display("%0t change", $time);
  c_member: cover property (@(posedge cb.s.q) 1)
    $display("%0t member", $time);
  c_past: cover property (@(posedge cb.gate) $past(n) == 1)
    $display("%0t past", $time);
  c_gated: cover property (@(posedge (clk && en)) n == 0 ##1 n == 1)
    $display("%0t gated", $time);
  c_list: cover property (@(posedge (clk && en) or negedge cb.gate) n > 2)
    $display("%0t list", $time);
  sequence two;
    @(posedge cb.gate) 1 ##1 1;
  endsequence
  initial forever @(two) $display("%0t sequence", $time);

  // CHECK: 5 change
  // CHECK-DAG: 15 gated
  // CHECK-DAG: 15 input 1
  // CHECK-DAG: 15 change
  // CHECK-DAG: 15 member
  // CHECK: 25 change
  // CHECK-NEXT: 38 list
  // CHECK-DAG: 45 sequence
  // CHECK-DAG: 45 list
  // CHECK-DAG: 45 input 4
  // CHECK-DAG: 45 change
  // CHECK-DAG: 45 past
  // CHECK: end
  initial begin
    #7 gate = 1;
    s.q = 1;
    #14 gate = 0;
    #11 en = 0;
    #6 en = 1;
    #4 gate = 1;
    #6 $display("end");
    $finish(0);
  end
endmodule
