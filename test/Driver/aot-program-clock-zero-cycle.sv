// RUN: talos -O1 --vpi=off --native-scheduler=aot %s -o %t
// RUN: %t | FileCheck %s

// A clocking block tracker records every edge of its clock in the runtime,
// also one that generated code writes and publishes through its static
// fanout (IEEE 1800-2023 14.10). The program drives its own clock in the
// Reactive region, so its ##0 asks the runtime whether that edge's clocking
// block event is still to come (14.11): it is, after the next active region
// set (4.5), where the module's nonblocking update happens.
// CHECK: PASS t=1 pq=1

program stimulus;
  default clocking pcb @(posedge top.pclk); endclocking
  initial #1 top.pclk = 1;
  initial begin
    @(posedge top.pclk); ##0;
    $display("PASS t=%0t pq=%0d", $time, top.pq);
  end
endprogram

module top;
  bit pclk = 0;
  int pq = 0;
  stimulus p();
  always @(posedge pclk) pq <= 1;
endmodule
