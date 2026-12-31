// RUN: talos -emit-sim %s -o - | FileCheck %s
module nested(input wire clock, gate, data, output logic q);
  always @(posedge clock) begin
    @(posedge gate);
    q = data;
  end
  specify
    (posedge clock => (q +: data)) = 2;
  endspecify
endmodule
// CHECK: simulation.timing_path.procedural.register
// CHECK: simulation.timing_path.mark_activation
// CHECK: simulation.ref.store_procedural_path
