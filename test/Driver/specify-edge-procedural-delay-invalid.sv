// RUN: talos -emit-sim %s -o - | FileCheck %s
module delayed(input wire clock, data, output logic q);
  always @(posedge clock)
    #1 q = data;
  specify
    (posedge clock => (q +: data)) = 2;
  endspecify
endmodule
// CHECK: simulation.timing_path.procedural.register
// CHECK: simulation.timing_path.mark_activation
// CHECK: simulation.ref.store_procedural_path
