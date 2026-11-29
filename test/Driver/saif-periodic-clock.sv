// RUN: talos -O3 --vpi=off --saif=%t.saif %s -o %t.exe
// RUN: %t.exe
// RUN: FileCheck %s --input-file=%t.saif

// IEEE 1801-2018 Annex I: SAIF counts every transition of a recorded signal,
// here a periodic clock and the counter it drives, also when the design
// would otherwise run on the generated eval form, which does not publish
// those transitions.
module saif_periodic_clock;
  logic clk = 0;
  logic [3:0] cnt = 0;
  always #5 clk = ~clk;
  always_ff @(posedge clk) cnt <= cnt + 4'd1;
  initial #100 $finish;
endmodule

// CHECK: (clk
// CHECK-SAME: (TC 20)
// CHECK: (cnt[0]
// CHECK-SAME: (TC 10)
