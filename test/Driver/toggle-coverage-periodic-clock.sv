// RUN: talos -O3 --vpi=off --coverage=toggle %s -o %t.exe
// RUN: %t.exe --coverage-output=%t.obcov
// RUN: talos-cov report --format=text %t.obcov | FileCheck %s
// RUN: not talos -O3 --vpi=off --coverage=toggle --native-scheduler=eval %s -o %t.eval 2>&1 | FileCheck %s --check-prefix=EVAL

// IEEE 1800-2023 19.5: toggle coverage records every committed transition of
// a covered signal, here a periodic clock and the counter it drives. The
// generated eval form stores those signals without publishing their
// transitions, so automatic scheduling does not choose it for such a design,
// and an explicit request for it is rejected.
module toggle_coverage_periodic_clock;
  logic clk = 0;
  logic [3:0] cnt = 0;
  always #5 clk = ~clk;
  always_ff @(posedge clk) cnt <= cnt + 4'd1;
  initial #100 $finish;
endmodule

// CHECK: toggle: 90.00% (9/10)
// EVAL: error: the eval scheduler does not record transitions for toggle coverage or SAIF; use --native-scheduler=auto or aot
