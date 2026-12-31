// RUN: talos -O0 -emit-sim %s -o - | FileCheck %s --check-prefix=SIM

module specify_transition_delays_strength_pair(
    input wire data, input wire enable, output wire destination);
  bufif1 (strong1, pull0) gate(destination, data, enable);
  specify
    (data, enable *> destination) =
        (1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12);
  endspecify
endmodule

// Both banks feed one output. Each pair keeps all twelve transitions.
// SIM: simulation.timing_path.procedural.register
// SIM-SAME: drivers({{%[a-zA-Z0-9_]+}}, {{%[a-zA-Z0-9_]+}} :
// SIM-SAME: delays = array<i64: 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12>
// SIM: simulation.timing_path.procedural.register
// SIM-COUNT-2: simulation.driver.drive_delayed_net
