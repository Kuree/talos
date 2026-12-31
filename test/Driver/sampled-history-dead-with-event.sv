// RUN: talos --std=1800-2023 -O3 --vpi=off -emit-sim %s -o - | FileCheck %s --check-prefix=IR
// RUN: talos --std=1800-2023 -O3 --vpi=off %s -o %t
// RUN: %t | FileCheck %s

// The event uses the step notification directly. The unread history
// has no other consumer, so the copy process can go (4.3, 16.9.3).
module top;
  bit c;
  int q, ignored, count;
  always #3 c = !c;
  always @(posedge c) q <= q + 1;
  assign ignored = $past(q, 2, , @(posedge c));
  always @($sampled(q)) count++;
  initial begin
    #61 $strobe("%0d %0d", q, count);
    #1 $finish(0);
  end
endmodule

// CHECK: 10 10
// IR: simulation.time_step.notify
// IR-NOT: simulation.spawn @__talos_sampled_publish
// IR: simulation.suspend.change
