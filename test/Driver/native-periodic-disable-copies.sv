// RUN: talos -O3 %s -o %t
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t 2> %t.diag | FileCheck %s
// RUN: FileCheck %s --check-prefix=DIAG < %t.diag

// All contributions follow one bit. The reduction cannot pulse between
// writes, so this clock can drain periodic slots (11.4.9, 16.12).
// CHECK: 64 128 192 256 0 15
// DIAG: periodic_preparations={{[1-9][0-9]*}} periodic_clocks_high_water=1 periodic_slot_drains={{[1-9][0-9]*}}
module top;
  bit clk;
  int q, a, b, d, failures;
  wire [5:0] copies;
  for (genvar i = 0; i < 6; i++) assign copies[i] = q[1];
  always #1 clk = !clk;
  always @(posedge clk) q <= q + 1;
  always @(posedge clk) a <= a + 2;
  always @(posedge clk) b <= b + 3;
  always @(posedge clk) d <= d + 4;
  assert property (@(posedge clk) disable iff (&copies) 1 |=> 0)
    else failures++;
  initial begin
    #128 $display("%0d %0d %0d %0d %0d %0d", q, a, b, d, copies, failures);
    $finish(0);
  end
endmodule
