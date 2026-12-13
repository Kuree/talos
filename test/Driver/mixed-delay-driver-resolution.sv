// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 6.6.1, Table 6-2. The delayed contribution first
// conflicts with the direct one, releases it, then conflicts again.
module top;
  logic direct = 1, delayed = 0;
  wire w;
  assign w = direct;
  assign #3 w = delayed;
  initial begin
    #10 $display("conflict %b", w);
    delayed = 1'bz;
    #10 $display("released %b", w);
    direct = 0;
    delayed = 1;
    #10 $display("conflict %b", w);
  end
endmodule
// CHECK: conflict x
// CHECK-NEXT: released 1
// CHECK-NEXT: conflict x
