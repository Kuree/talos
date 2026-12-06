// RUN: talos -O3 --native-scheduler=eval --top=top %s -o %t
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t > %t.out 2> %t.diag
// RUN: FileCheck %s --match-full-lines < %t.out
// RUN: FileCheck %s --check-prefix=PERIODIC < %t.diag

// IEEE 1800-2023 9.2.1 (lrm-2023.txt:14011-14013): the initial stops after
// its last wait. $monitor reports the changes at the end of each time step
// (21.2.3, lines 43783-43792). The clock must keep running after the setup
// continuation returns. The earlier monitored samples also check the live
// prefix, which already ran correctly before the fix.
// CHECK: t=0 count=0 setup=0
// CHECK-NEXT: t=5 count=1 setup=0
// CHECK-NEXT: t=15 count=2 setup=0
// CHECK-NEXT: t=20 count=2 setup=1
// CHECK-NEXT: t=25 count=3 setup=1
// CHECK-NEXT: t=35 count=4 setup=1
// CHECK-NEXT: t=45 count=5 setup=1
// CHECK-NOT: {{.}}
// PERIODIC: periodic_preparations={{[1-9][0-9]*}} periodic_clocks_high_water=1 periodic_slot_drains=0

module observed(input bit clk, output bit [7:0] count);
  always @(posedge clk) count <= count + 1;
endmodule

module top;
  bit clk, setup_done;
  wire [7:0] count;
  observed dut(clk, count);
  initial forever #5 clk = ~clk;
  initial $monitor("t=%0t count=%0d setup=%b", $time, count, setup_done);
  initial begin
    repeat (2) @(negedge clk);
    setup_done = 1;
    @(negedge clk);
  end
  initial #46 $finish;
endmodule
