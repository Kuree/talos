// RUN: talos -emit-sim %s -o - | FileCheck %s
module initial_writer(input wire clock, data, output logic q);
  initial q = data;
  specify
    (posedge clock => (q +: data)) = 2;
  endspecify
endmodule
// CHECK: simulation.timing_path.procedural.register
// CHECK: simulation.ref.store_procedural_path
