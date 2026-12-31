// RUN: talos -emit-sim %s -o - | FileCheck %s
module comb_unrelated(input wire clock, data, output logic q);
  always_comb
    q = data;
  specify
    (posedge clock => (q +: data)) = 2;
  endspecify
endmodule
// CHECK: simulation.timing_path.procedural.register
// CHECK: simulation.timing_path.mark_activation
// CHECK: simulation.ref.store_procedural_path
