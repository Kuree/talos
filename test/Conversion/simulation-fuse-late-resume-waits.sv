// RUN: talos -emit-sim %s -o - | FileCheck %s
// RUN: talos -emit-slang %s | talos-opt --test-talos-native-backend='scheduler=auto' -o /dev/null

// Fragments that wait on the same edge form one cohort only if their waiters
// resume in the same region. Each initial waits on posedge clk, resuming in
// Active, and then for two cycles of the default clocking: the first is the
// clocking block event of the same time step, and the second waits on posedge
// clk, resuming after the Observed region (IEEE 1800-2023 4.5, 14.10,
// 14.11). Mixing the two kinds put one process in two cohorts, which failed
// planning under auto. Each always waits twice on posedge clk, resuming in
// Active both times; a fusion takes one wait of each process, so neither
// always joins one.
// CHECK-LABEL: simulation.design
// CHECK-NOT: static_fusion
// CHECK: simulation.suspend.edge posedge %{{.+}} to ^{{.+}} <{resume_region = 9 : i32

module top;
  bit clk = 0;
  always #5 clk = ~clk;
  default clocking cb @(posedge clk); endclocking
  initial begin @(posedge clk); ##2; $display("C1 t=%0t", $time); end
  initial begin @(posedge clk); ##2; $display("C2 t=%0t", $time); end
  initial begin @(posedge clk); ##2; $display("C3 t=%0t", $time); end
  int a, b;
  always begin @(posedge clk); a++; @(posedge clk); a--; end
  always begin @(posedge clk); b++; @(posedge clk); b--; end
  initial #40 $finish;
endmodule
