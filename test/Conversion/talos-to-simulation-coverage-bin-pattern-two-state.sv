// RUN: talos --two-state -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 19.5.4, 19.5.7: a wildcard bin treats the x and z bits of
// its values as both 0 and 1, and any other bin drops a value with x or z
// bits. A bin value is part of the coverage model, so two-state execution
// keeps the unknown bits its constant spells: 4'b1?00 reaches the runtime as
// a four-state constant, and a known value stays two-state.

module top;
  bit [3:0] v;
  covergroup cg;
    coverpoint v {
      wildcard bins q[] = {4'b1?00};
      bins k = {4'b0011};
    }
  endgroup
  cg c = new;
endmodule

// CHECK-LABEL: simulation.func private @unit_2(
// CHECK: simulation.logic.constant -4 : i4, 4 : i4 : !simulation.logic<4>
// CHECK-NEXT: arith.constant 3 : i4
