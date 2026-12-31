// RUN: talos -emit-sim %s -o - | FileCheck %s
module dynamic_select(input wire clock, data, input int index,
                      output logic [3:0] q);
  always @(posedge clock)
    q[index] = data;
  specify
    (posedge clock *> (q +: data)) = 2;
  endspecify
endmodule
// CHECK: simulation.timing_path.procedural.register
// CHECK: simulation.timing_path.mark_activation
// CHECK: simulation.ref.array_element
// CHECK: simulation.ref.store_procedural_path
