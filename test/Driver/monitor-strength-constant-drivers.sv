// RUN: talos -O3 -emit-sim %s -o - | FileCheck %s --check-prefix=IR
// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// IEEE 1800-2023 21.2.1.4, 21.2.3: constant drivers never change the strength of
// a wire. With one driver for each bit, all of the same strengths, the value of
// the bit tells its strength. An index that selects no bit shows StX, which is
// also what strong drivers supply for x. No comparison formats a strength then.
module top;
  wire both;
  assign (weak0, weak1) both = 1'b1;
  assign (pull0, pull1) both = 1'b1;
  wire [1:0] split;
  assign (weak0, weak1) split[0] = 1'b1;
  assign (weak0, weak1) split[1] = 1'b1;
  wire [1:0] w = 2'b10;
  int k;
  initial begin
    $monitor("%0d %v %v %v", $time, both, split[k[0]], w[k % 3]);
    #1 k = 1;
    #1 k = 2;
    #1 k = 5;
    #1 k = 3;
    #1 k = -1;
    #1 $finish(0);
  end
endmodule

// IR: simulation.monitor.current
// IR-NOT: simulation.string.output_format
// IR: simulation.observer.bind
// CHECK: {{^}}0 Pu1 We1 St0
// CHECK-NEXT: {{^}}1 Pu1 We1 St1
// CHECK-NEXT: {{^}}2 Pu1 We1 StX
// CHECK-NEXT: {{^}}4 Pu1 We1 St0
// CHECK-NEXT: {{^}}5 Pu1 We1 StX
// CHECK-NOT: {{^[0-9]}}
