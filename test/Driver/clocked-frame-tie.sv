// RUN: talos -O3 --two-state %s -o %t && env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t > %t.out 2> %t.log
// RUN: FileCheck %s --check-prefix=LOOP < %t.log
// RUN: FileCheck %s --check-prefix=SUM < %t.out
// RUN: talos -O3 -DINITIAL %s -o %t.init && %t.init > %t.auto
// RUN: talos -O3 -DINITIAL --native-scheduler=generic %s -o %t.gen && %t.gen | diff -u %t.auto -

// The task returns when the falling-edge block captures its NBA. The
// process it wakes must also see the old count (IEEE 1800-2023 4.4.2.2-4,
// 4.5, 9.4.2, 13.3). The loop keeps the clock throughout.
// LOOP: periodic_preparations=1 periodic_clocks_high_water=1
// SUM: 250 210 190
//
// An initial procedure can arm the very edge on which its delay expires.
// Both orders are legal in Active (4.7). Use the ordinary scheduler's
// choice for this tie.
module top;
  bit clk, pulse;
  int n, q[8], s, falls, seen;
`ifdef INITIAL
  initial forever begin
    @(posedge clk);
    s++;
    #10;
  end
  always @(posedge clk) @(negedge clk) n++;
  always @(posedge clk) q[3] <= q[3] + 1;
`else
  always @(posedge clk) n <= n + 1;
  always @(negedge clk) falls <= falls + 1;
  always @(pulse) seen <= seen + falls;
  for (genvar i = 0; i < 8; i++)
    always_ff @(posedge clk) q[i] <= q[i] + n + i;
  task automatic take;
    #5;
    s <= s + n;
    pulse = !pulse;
  endtask
  always @(posedge clk) take();
`endif
  always #5 clk = !clk;
  initial begin
    #202;
    $display("%0d %0d %0d", q[3], s, seen);
    $finish(0);
  end
endmodule
