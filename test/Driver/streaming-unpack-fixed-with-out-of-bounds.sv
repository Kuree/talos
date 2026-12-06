// RUN: talos --std=1800-2023 -O1 %s -o %t
// RUN: not --status=19 %t 2>&1 | FileCheck %s

// IEEE 1800-2023 11.4.14.4 (LRM lines 18892–18896) unpacks the part
// within the fixed array's bounds and requires an error for the range.
module top;
  logic [7:0] data[0:3];
  int first = 3;
  logic [15:0] source = 16'h1122;

  final $display("data=%h%h%h%h", data[0], data[1], data[2], data[3]);

  initial begin
    data = '{8'haa, 8'hbb, 8'hcc, 8'hdd};
    {>>{data with [first +: 2]}} = source;
  end
endmodule

// CHECK-DAG: streaming with fixed array range is out of bounds
// CHECK-DAG: data=aabbcc11
