// RUN: talos -O3 -emit-sim %s -o - | FileCheck %s --check-prefix=IR
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// A single driver gives every bit the same strength for the same logic
// value (IEEE 1800-2023 21.2.1.4, 21.2.3). Format it only for display.
module top;
  wire [0:3] w;
  assign (weak1, pull0) w = 4'b0011;
  bit [1:0] i;
  initial begin
    $monitor("%0d %v", $time, w[i]);
    #1 i = 1;
    #1 i = 2;
    #1 i = 3;
    #1 i = 0;
    #1 $finish(0);
  end
endmodule

// IR: simulation.monitor.current
// IR-NOT: simulation.string.output_format
// IR-NOT: simulation.monitor.sampled
// IR: simulation.observer.bind
// CHECK: 0 Pu0
// CHECK-NEXT: 2 We1
// CHECK-NEXT: 4 Pu0
