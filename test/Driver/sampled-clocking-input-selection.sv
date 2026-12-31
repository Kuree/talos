// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// Select from the input already sampled by the clocking block (16.5.1).
module top;
  bit c;
  int a[2] = '{4,5};
  clocking cb @(posedge c);
    input #1step a;
  endclocking
  always @(cb) $display("%0d", $sampled(cb.a[1]));
  initial begin
    #1 a[1] = 10; c <= 1;
    #1 c = 0;
    #1 a[1] = 12; c <= 1;
    #1;
  end
endmodule

// CHECK: 5
// CHECK-NEXT: 10
