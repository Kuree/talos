// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 F.5.3.2: an attempt ends at the clock tick that decides it. It
// has failed when no later letters could let it hold, even ones that satisfy
// every Boolean expression, and it has passed when it holds even if later
// letters satisfy none. A disable iff or an abort condition that comes after
// that tick no longer changes the result (F.5.3.1), and neither does the end of
// the run.
module sva_decided_attempt;
  bit clk, rst;
  bit a = 1, c, d;
  always #5 clk = ~clk;
  default clocking @(posedge clk); endclocking
  `define SHOW(ID) $display(`"ID pass %0t`", $time); else $display(`"ID fail %0t`", $time)

  // Without c, c within a cannot match any more after the first tick.
  assert property ((c within a) |-> not (a ##1 a)) `SHOW(vacuous);
  assert property (disable iff (rst) (c within a) |-> not (a ##1 a))
    `SHOW(disabled);
  assert property (reject_on (rst) (c within a) |-> not (a ##1 a))
    `SHOW(rejected);
  assert property (accept_on (rst) (c within a) #-# not (a ##1 !a))
    `SHOW(accepted);
  assert property ((c within a) #-# not (a ##1 !a)) `SHOW(followed);
  assert property (a |-> strong(c within a) or not (a ##1 1'b1)) `SHOW(strongly);
  assert property (a |-> weak(c within a) or not (a ##0 a)) `SHOW(weakly);
  assert property (not (c within a)) `SHOW(negated);
  // The lengths two and three never meet once c or d would have to be true.
  assert property (not ((a ##1 a) intersect
                        first_match((c ##1 a) or (a ##2 a)))) `SHOW(lengths);
  // A Boolean expression needs its letter, even a constant one.
  assert property (not strong(c within a) and weak(a ##1 1'b1))
    `SHOW(constant);

  initial begin
    #6 rst = 1;
    #1 rst = 0;
    #10 $display("end");
    $finish(0);
  end
endmodule

// CHECK-DAG: lengths pass 5
// CHECK-DAG: vacuous pass 5
// CHECK-DAG: disabled pass 5
// CHECK-DAG: rejected pass 5
// CHECK-DAG: accepted fail 5
// CHECK-DAG: followed fail 5
// CHECK-DAG: weakly fail 5
// CHECK-DAG: negated pass 5
// CHECK-DAG: lengths pass 15
// CHECK-DAG: constant pass 15
// CHECK-DAG: vacuous pass 15
// CHECK-DAG: disabled pass 15
// CHECK-DAG: rejected pass 15
// CHECK-DAG: accepted fail 15
// CHECK-DAG: followed fail 15
// CHECK-DAG: strongly fail 15
// CHECK-DAG: weakly fail 15
// CHECK-DAG: negated pass 15
// CHECK: end
// CHECK-DAG: constant pass 17
// CHECK-DAG: strongly fail 17
// CHECK-NOT: {{pass|fail}}
