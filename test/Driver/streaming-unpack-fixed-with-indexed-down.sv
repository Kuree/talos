// RUN: talos --std=1800-2023 -O1 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 11.4.14.4 (LRM lines 18876–18891 and 18911–18912)
// permits an indexed-down range on an ascending array. The selected index
// order is 1, 2 and the right-to-left stream provides the bytes 22, 11.
module top;
  logic [7:0] data[0:3];
  int first = 2;
  int count = 2;
  logic [15:0] source = 16'h1122;

  initial begin
    data = '{8'haa, 8'hbb, 8'hcc, 8'hdd};
    {<<8{data with [first -: count]}} = source;
    $display("data=%h%h%h%h", data[0], data[1], data[2], data[3]);
    $finish;
  end
endmodule

// CHECK: data=aa2211dd
