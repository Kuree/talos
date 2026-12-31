// RUN: talos -emit-sim %s -o - | FileCheck %s
module event_list(input wire clock, reset, data, output logic q);
  always @(posedge clock or posedge reset)
    q = data;
  specify
    (posedge clock => (q +: data)) = 2;
  endspecify
endmodule
// CHECK: simulation.timing_path.procedural.register
// CHECK: simulation.timing_path.mark_activation
// CHECK: simulation.ref.store_procedural_path
