// RUN: talos -emit-sim %s -o - | FileCheck %s --check-prefix=SIM
// RUN: talos -emit-slang %s | talos-opt --test-talos-native-backend='scheduler=eval timing=true' -o /dev/null 2>&1 | FileCheck %s

// IEEE 1800-2023 14.10: the clocking block event is triggered in the Observed
// region, and `always @(cb)` executes in the first Active region after that
// Observed region, not with the clocked always in the Active region of the
// clk update. Its wait resumes in Post-Observed (resume_region = 9), whose
// events the reference algorithm moves back to Active (4.5). Generated
// evaluation runs only Active and Inactive resumptions, so eval keeps this
// waiter runtime-owned instead of failing to find a generated owner for its
// wait on clk. The clocked always still has its generated owner.
// SIM-LABEL: simulation.func private @unit_5(
// SIM: simulation.suspend.edge posedge %{{.+}} to ^{{.+}} <{resume_region = 9 : i32
// CHECK: talos eval owner: bit=0 actor={{[0-9]+}} continuation={{[0-9]+}}
// CHECK: talos eval runtime boundary: component={{[0-9]+}} body=<runtime:unit_5:0>

module top;
  logic clk = 0;
  logic [7:0] q = 0;
  int n = 0;
  always #5 clk = ~clk;
  always @(posedge clk) q++;
  clocking cb @(posedge clk);
  endclocking
  always @(cb) n++;
  initial #52 $finish;
endmodule
