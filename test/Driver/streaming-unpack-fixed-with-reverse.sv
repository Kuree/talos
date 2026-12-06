// RUN: talos --std=1800-2023 -O1 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 11.4.14.2–11.4.14.4 (LRM lines 18807–18810,
// 18823–18829, and 18911–18912) takes the short block from the trailing
// end of the six-bit prefix and only updates the selected array elements.
module top;
  logic [2:0] data[0:3];
  logic [7:0] source = 8'b1101_11_00;

  initial begin
    data = '{3'b010, 3'b000, 3'b011, 3'b001};
    {<<4{data with [1:2]}} = source;
    $display("data=%b", {data[0], data[1], data[2], data[3]});
    $finish;
  end
endmodule

// CHECK: data=010111101001
