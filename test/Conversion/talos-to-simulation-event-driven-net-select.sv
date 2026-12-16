// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 9.4.2, 6.6: an edge on a select of a net is one of the
// selected bits of the net's resolved value. A process that drives the net
// through a clocking block output (14.16) still watches the net there, not
// its own driver.

module top;
  bit clk;
  wire [1:0] q;
  clocking cb @(posedge clk);
    output q;
  endclocking
  initial begin
    @(cb);
    cb.q <= 2'b10;
    @(posedge q[1]);
  end
endmodule

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: %arg2: !simulation.net<!simulation.packed_array<1 : 0 x !simulation.logic<1>>>
// CHECK: %[[BIT:.*]] = simulation.net.extract %arg2 from 1 : !simulation.net<!simulation.packed_array<1 : 0 x !simulation.logic<1>>> -> !simulation.net<!simulation.logic<1>>
// CHECK-NEXT: simulation.suspend.edge posedge %[[BIT]] to
