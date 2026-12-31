// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// IEEE 1800-2023 21.2.1.4, 21.2.3: a constant driver with a delay changes the
// strength of a wire once, and drivers of other strengths give bits of the same
// value another strength. The value stays 1 each time.
module top;
  wire late;
  assign (weak0, weak1) late = 1'b1;
  assign #1 late = 1'b1;
  wire [1:0] mixed;
  assign (weak0, weak1) mixed[0] = 1'b1;
  assign (pull0, pull1) mixed[1] = 1'b1;
  bit i;
  initial begin
    $monitor("%0d %v %v", $time, late, mixed[i]);
    #2 i = 1;
    #1 $finish(0);
  end
endmodule

// CHECK: {{^}}0 StX We1
// CHECK-NEXT: {{^}}1 St1 We1
// CHECK-NEXT: {{^}}2 St1 Pu1
// CHECK-NOT: {{^[0-9]}}
