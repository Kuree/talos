// RUN: talos --std=1800-2023 -O1 %s -o %t
// RUN: not --status=19 %t 2>&1 | FileCheck %s

// IEEE 1800-2023 11.4.14.3 (LRM lines 18823–18828) requires an error
// if the source has fewer bits than the target needs.
module top;
  logic [7:0] data[0:3];
  int count = 3;
  logic [15:0] source = 16'h1122;

  final $display("data=%h%h%h%h", data[0], data[1], data[2], data[3]);

  initial begin
    data = '{8'haa, 8'hbb, 8'hcc, 8'hdd};
    {>>{data with [0 +: count]}} = source;
  end
endmodule

// CHECK-DAG: streaming with range consumes more bits than the source
// CHECK-DAG: data=aabbccdd
