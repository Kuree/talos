// RUN: talos -O3 --vpi=full --mlir-timing %s -o %t 2> %t.plan
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t 2> %t.diag | FileCheck %s --match-full-lines --implicit-check-not=assertion
// RUN: FileCheck %s --check-prefix=PLAN < %t.plan
// RUN: FileCheck %s --check-prefix=DIAG < %t.diag

module dut(input var bit clk, input wire rst_n, input var bit ack);
  timeunit 1ns; timeprecision 1ns;
  assert property (@(posedge clk) disable iff (!rst_n) ack)
    $display("assertion passed at %0d", $time);
    else $display("assertion failed at %0d", $time);
  // Its attempts last until the next tick, so the runtime watches `rst_n`.
  assert property (@(posedge clk) disable iff (!rst_n) 1 |=> 1);
endmodule

module tb;
  timeunit 1ns; timeprecision 1ns;
  bit clk, rst_n, ack;
  int count;
  dut checked(clk, rst_n, ack);

  always #5 clk = !clk;
  always_ff @(posedge clk) count <= count + 1;

  initial begin
    #10 rst_n = 1;
    #10 rst_n = 0;
    #10 rst_n = 1;
    ack = 1;
    #10 ack = 0;
    #10 rst_n = 0;
    #10 $display("finished at %0d count=%0d", $time, count);
    $finish;
  end
endmodule

// CHECK: assertion failed at 15
// CHECK-NEXT: assertion passed at 35
// CHECK-NEXT: assertion failed at 45
// CHECK-NEXT: finished at 60 count=6
// PLAN: talos eval runtime-calendar eligibility: {{.*}} observers=1 {{.*}} eligible=1
// DIAG: eval_dispatches={{[1-9][0-9]*}}
