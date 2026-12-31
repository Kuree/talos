// RUN: talos -emit-slang %s | talos-opt --convert-slang-to-talos '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 30.4.1 allows a variable as a module path destination. Each
// path rule is registered at startup and writes select the active path delay
// at write time (30.5.3).
module cell_t(input wire a, input wire b, output reg q);
  timeunit 1ns; timeprecision 1ns;
  always @* q = a;
  specify
    (a => q) = 3;
    (b => q) = 3;
  endspecify
endmodule

// CHECK-COUNT-2: simulation.timing_path.procedural.register
// CHECK: simulation.timing_path.mark_activation
// CHECK: simulation.ref.store_procedural_path %{{.*}} to %{{.*}} site {{[0-9]+}} nonblocking = false
