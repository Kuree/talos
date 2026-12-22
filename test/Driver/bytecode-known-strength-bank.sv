// RUN: talos -O3 --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

module top;
  wire [2:0] n;
  bufif1 #2 g(n[1], 1'b1, 1'b1);
  initial begin
    #1 $display("%b", n);
    #2 $display("%b", n);
  end
endmodule
// CHECK: zxz
// CHECK-NEXT: z1z
