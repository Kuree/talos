// RUN: talos --std=1800-2023 -O1 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 11.4.14.4 (LRM lines 18885–18896 and 18911–18912)
// evaluates the width after unpacking the count and updates only selected members.
module top;
  logic [7:0] data[0:-3];
  int first = -2;
  byte count, tail;
  logic [31:0] source = 32'h02_11_22_33;
  logic [15:0] before_unpack;

  initial begin
    data = '{8'haa, 8'hbb, 8'hcc, 8'hdd};
    before_unpack = {>>{data with [-1:-2]}};
    $display("packed=%h", before_unpack);
    {>>{count, data with [first +: count], tail}} = source;
    $display("count=%0d data=%h%h%h%h tail=%h",
             count, data[0], data[-1], data[-2], data[-3], tail);
    $finish;
  end
endmodule

// CHECK: packed=bbcc
// CHECK-NEXT: count=2 data=aa1122dd tail=33
