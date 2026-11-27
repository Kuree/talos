// RUN: talos -emit-sim %s | FileCheck %s --check-prefix=SIM
// RUN: talos -emit-slang %s | talos-opt --test-talos-native-backend='scheduler=eval timing=true' -o /dev/null 2>&1 | FileCheck %s

// A clocking block whose event is an event list is watched by a monitor
// process that triggers the block's event in the Observed region (IEEE
// 1800-2023 14.10), after every process of the active region set that waits
// for it this time step has done so (15.5.2). The monitor resumes there, so
// the runtime owns it, and forced eval keeps the generated owners of the
// other processes.
// SIM: simulation.suspend.any {{.*}}resume_region = 8 : i32
// SIM-NEXT: ^bb
// SIM-NEXT: simulation.event.trigger
// CHECK: talos eval owner: bit=0
// CHECK: talos eval owner: bit=1
// CHECK-NOT: error:

module top;
  logic clk1 = 0, clk2 = 0;
  int q = 0;
  always #5 clk1 = ~clk1;
  always #7 clk2 = ~clk2;
  global clocking sys @(clk1 or clk2); endclocking
  always @(clk1 or clk2) q <= q + 1;
  always @(clk1 or clk2) $display("%0t q=%0d", $time, q);
  initial #30 $finish;
endmodule
