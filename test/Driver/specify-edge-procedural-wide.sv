// RUN: talos -emit-sim %s -o - | FileCheck %s
// RUN: talos -O0 %s -o %t.native
// RUN: talos -O0 --execution-tier=bytecode %s -o %t.bytecode

module specify_edge_procedural_wide(
    input wire clock, input wire [4095:0] data,
    output logic [4095:0] destination);
  always @(posedge clock)
    destination <= data;
  specify
    (posedge clock *> (destination +: data)) = 2;
  endspecify
endmodule

// One registration and one packed write operation: neither the frontend IR
// nor runtime actor state grows per destination bit.
// CHECK-COUNT-1: simulation.timing_path.procedural.register
// CHECK-COUNT-1: simulation.timing_path.mark_activation
// CHECK-COUNT-1: simulation.ref.store_procedural_path
