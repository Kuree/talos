// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t.native && %t.native | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// Resolve both drivers before choosing the transition (6.6, 28.12).
// Release shows the current drive without waiting for a path (10.6.2).
module cell_t(input wire a, b, output wire y);
  assign (weak0, weak1) y = a;
  assign y = b;
  specify
    (a => y) = 7;
    (b => y) = 3;
  endspecify
endmodule
module top;
  logic a=0, b=0;
  wire y;
  cell_t dut(a,b,y);
  always @(y) if ($time>10) $display("%0d %v",$time,y);
  initial begin
    #20 a=1;
    #10 b='z;
    #10 b=1;
    #1 $display("%0d %v",$time,y);
    #9 b=0;
    #1 force dut.y=1;
    #1 release dut.y;
    #5 $display("%0d %v",$time,y);
  end
endmodule
// CHECK: 33 We1
// CHECK-NEXT: 41 St1
// CHECK-NEXT: 52 St0
// CHECK-NEXT: 57 St0
