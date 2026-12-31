// RUN: talos -emit-sim %s -o - | FileCheck %s
module comb_lhs_only(input wire source, data, output logic q);
  always_comb begin
    force source = data;
    q = data;
  end
  specify
    (posedge source => (q +: data)) = 2;
  endspecify
endmodule
// CHECK: simulation.timing_path.procedural.register
// CHECK: simulation.timing_path.mark_activation
// CHECK: simulation.ref.store_procedural_path
