// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 7.4.6: an X or Z bit in a bound of an unpacked slice makes
// the index invalid. Every element then takes an index past the declared
// range, so a read gives the nonexistent-entry value and a write does nothing,
// instead of the X bits being read as 0.

module top(input logic [1:0] four, input bit [1:0] two);
  int up[4];
  int down[3:0];
  int part[2];

  // CHECK-LABEL: simulation.func private @unit_0(
  // CHECK: %[[UP_KNOWN:.+]] = simulation.logic.compare case_eq
  // CHECK: arith.select %[[UP_KNOWN]], %{{.+}}, %c4_i65 : i65
  // CHECK: arith.select %[[UP_KNOWN]], %{{.+}}, %c4_i65 : i65
  // CHECK: simulation.return
  initial part = up[four +: 2];

  // CHECK-LABEL: simulation.func private @unit_1(
  // CHECK: %[[DOWN_KNOWN:.+]] = simulation.logic.compare case_eq
  // CHECK: arith.select %[[DOWN_KNOWN]], %{{.+}}, %c4_i65 : i65
  // CHECK: arith.select %[[DOWN_KNOWN]], %{{.+}}, %c4_i65 : i65
  // CHECK: simulation.return
  initial down[four -: 2] = part;

  // A two-state bound is always valid.
  // CHECK-LABEL: simulation.func private @unit_2(
  // CHECK-NOT: arith.select
  // CHECK: simulation.return
  initial part = up[two +: 2];

  final $display("%p %p", down, part);
endmodule
