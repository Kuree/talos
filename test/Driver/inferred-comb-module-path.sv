// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// Only the delayed output wakes the inferred reader (9.2.2.2.1, 30.7).
`timescale 1ns/1ns
module delay_cell(input wire a, output wire z);
  assign z=a;
  specify
    (a => z) = 3;
  endspecify
endmodule
module top;
  bit a;
  wire z;
  delay_cell u(a,z);
  int last;
  bit seen;
  always_comb begin seen=z; last=$time; end
  initial begin
    #5 a=1;
    #1 $display("%b",seen);
    #3 $display("%b %0d",seen,last);
    $finish(0);
  end
endmodule
// CHECK: 0
// CHECK-NEXT: 1 8
