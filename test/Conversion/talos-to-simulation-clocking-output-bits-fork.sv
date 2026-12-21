// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 14.3, 14.16: a fork branch can drive a clocking output. One
// associated with bits of a signal used to crash the compiler there, and one
// associated with a net was refused: the branch did not have the signals of
// the output expression or the driver of the net.

module top;
  bit clk;
  logic [7:0] v;
  wire [3:0] n;
  clocking cb @(posedge clk);
    output low = v[3:0];
    output n;
  endclocking
  initial fork
    cb.low <= 4'h1;
    cb.n <= 4'h2;
  join
endmodule

// CHECK-LABEL: simulation.func private @unit_0.fork.19.0.0(
// CHECK-SAME: %[[V:arg[0-9]+]]: !simulation.ref<!simulation.packed_array<7 : 0 x !simulation.logic<1>>>
// CHECK: %[[LOW:.+]] = simulation.ref.extract %[[V]] from 0
// CHECK: simulation.spawn @unit_0.fork.19.0.0.$clocking_output.{{[0-9.]+}}(%arg0, %[[LOW]],
// CHECK-LABEL: simulation.func private @unit_0.fork.19.1.1(
// CHECK-SAME: %[[N:arg[0-9]+]]: !simulation.driver<!simulation.packed_array<3 : 0 x !simulation.logic<1>>>
// CHECK: simulation.spawn @unit_0.fork.19.1.1.$clocking_output.{{[0-9.]+}}(%arg0, %[[N]],
