// RUN: talos -emit-sim %s -o - | FileCheck %s
module procedural_ifnone(input wire clock, data, output logic q);
  always @(posedge clock)
    q = data;
  specify
    ifnone (clock => q) = 2;
  endspecify
endmodule
// IEEE 1800-2023 30.4.4.4 makes ifnone a simple-path declaration firing on
// any source change; runtime edge tracking observes all transitions of clock.
// CHECK: simulation.timing_path.procedural.register{{.*}}condition_kind = 2 : i32
// CHECK: simulation.timing_path.mark_activation
// CHECK: simulation.ref.store_procedural_path
