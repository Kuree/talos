// RUN: %target_clang %target_pic -c %S/Inputs/net-word-bit.c -I%resource_dir/include -o %t.o
// RUN: talos -O3 --vpi=full %s %t.o -o %t.exe
// RUN: %t.exe | FileCheck %s --match-full-lines

module top;
  import "DPI-C" context function void deposit();
  wire [1:0] w[0:2];
  bit sibling, same;
  assign w[0] = {same, 1'b0};
  assign w[1] = {same, 1'b0};
  assign w[2] = {2{sibling}};
  initial begin
    #2 deposit();
    #2 $display("%b %b", w[0], w[1]);
    sibling = 1;
    #1 $display("%b %b", w[0], w[1]);
    same = 1;
    #1 $display("%b %b", w[0], w[1]);
  end
endmodule
// CHECK: 01 01
// CHECK-NEXT: 01 01
// CHECK-NEXT: 10 10
