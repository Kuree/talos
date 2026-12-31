// RUN: talos -emit-slang %s | talos-opt --convert-slang-to-talos '--lower-talos-to-sim=opt-level=0' | FileCheck %s
// RUN: talos -DPARTIAL -emit-slang %s | talos-opt --convert-slang-to-talos '--lower-talos-to-sim=opt-level=0' | FileCheck %s --check-prefix=PARTIAL

// IEEE 1800-2023 30.6: when a module contains both module path delays and
// distributed delays, the larger of the two is used for each path. The driver's
// delay is the distributed delay here, for each of the rise, fall and turn-off
// transitions.
module cell_t(input wire a, output wire y);
  timeunit 1ns; timeprecision 1ps;
`ifdef PARTIAL
  buf #2 g(y, a);
  specify if (a) (a => y) = 4; endspecify
`else
  buf #(6, 2) g(y, a);
  specify (a => y) = (4, 4); endspecify
`endif
endmodule
module top;
  timeunit 1ns; timeprecision 1ps;
  logic a = 0;
  wire y;
  cell_t d(a, y);
endmodule

// Keep the path and the primitive separate until resolution.
// CHECK: simulation.timing_path.procedural.register
// CHECK-SAME: delays = array<i64: 4000, 4000,
// CHECK: simulation.time.constant 2000
// CHECK: simulation.time.constant 6000
// CHECK: simulation.driver.drive_inertial
// PARTIAL: simulation.timing_path.procedural.register
// PARTIAL-SAME: condition_kind = 1
// PARTIAL-SAME: delays = array<i64: 4000,
// PARTIAL: simulation.time.constant 2000
// PARTIAL: simulation.driver.drive_inertial
