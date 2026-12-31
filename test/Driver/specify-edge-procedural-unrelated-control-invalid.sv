// RUN: talos -emit-sim %s -o - | FileCheck %s
module unrelated_control(input wire clock, data, output logic q);
  always @(posedge clock)
    q = data;
  specify
    (posedge data => (q +: data)) = 2;
  endspecify
endmodule
// CHECK: simulation.timing_path.procedural.register
// CHECK: simulation.timing_path.mark_activation
// CHECK: simulation.ref.store_procedural_path
