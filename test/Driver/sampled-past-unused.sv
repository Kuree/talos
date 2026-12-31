// RUN: talos --std=1800-2023 -O3 --vpi=off -emit-sim %s -o - | FileCheck %s --check-prefix=IR
// RUN: talos --std=1800-2023 -O3 --vpi=off %s -o %t
// RUN: %t | FileCheck %s

// The unused three-stage history must disappear even when another sample
// keeps the step publisher live. Only the single live shift register remains.
module top;
  bit c;
  int q, r, live, ignored;
  always #3 c = !c;
  always @(posedge c) begin
    q <= q + 1;
    r <= r + 2;
  end
  assign ignored = $past(q, 3, , @(posedge c));
  assign live = $past(r, 1, , @(posedge c));
  initial begin
    #61 $strobe("%0d %0d", q, live);
    #1 $finish(0);
  end
endmodule

// CHECK: 10 18
// IR: simulation.time_step.notify
// IR: simulation.storage.decl {{[0-9]+}} in 0 : i32 design <{{.*}}> {simulation.internal_state}
// IR-NOT: simulation.storage.decl {{[0-9]+}} in 0 : i32 design <{{.*}}> {simulation.internal_state}
