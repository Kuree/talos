// RUN: talos --two-state -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 11.4.6, 12.5.1: the x and z bits of a wildcard pattern do
// not care. Two-state execution keeps the bits of a constant pattern that a
// conditional, a cast or a select of a parameter forms, as it keeps a
// literal's, so the comparison masks those bits out.

module top;
  localparam logic [3:0] P = 4'b1?00;
  bit [3:0] v;
  initial
    $display("%b%b%b", v ==? (1 ? 4'b1?00 : 4'b0), v ==? $unsigned(4'b1x00),
             v[3:2] ==? P[3:2]);
endmodule

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: %[[V:[0-9]+]] = simulation.packed.flatten
// CHECK-NEXT: %[[MASKED:[0-9]+]] = arith.andi %[[V]], %c-5_i4 : i4
// CHECK-NEXT: %[[EQ:[0-9]+]] = arith.cmpi eq, %[[MASKED]], %c-8_i4 : i4
// CHECK: %[[HIGH:[0-9]+]] = arith.andi %{{[0-9]+}}, %c-2_i2 : i2
// CHECK-NEXT: %[[SEL:[0-9]+]] = arith.cmpi eq, %[[HIGH]], %c-2_i2 : i2
// CHECK: simulation.display %arg0 to %c1_i32(%0, %[[EQ]], %[[EQ]], %[[SEL]])
