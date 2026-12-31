// RUN: talos -O3 -emit-sim %s -o - | FileCheck %s --check-prefix=IR
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// One driver determines the strength of the wire. A change of its value
// suffices to detect a change of %v (IEEE 1800-2023 21.2.1.4, 21.2.3).
module top;
  bit drive;
  wire w;
  assign (weak1, weak0) w = drive;
  initial begin
    $monitor("%v", w);
    #1 drive = 1;
    #1 drive = 1;
    #1 $finish(0);
  end
endmodule

// IR: simulation.monitor.current
// IR-NOT: simulation.string.output_format
// IR: simulation.observer.bind
// CHECK: We0
// CHECK-NEXT: We1
// CHECK-NOT: We
