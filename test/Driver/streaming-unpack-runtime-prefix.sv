// RUN: talos --std=1800-2023 -O1 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 11.4.14.3–11.4.14.4 (LRM lines 18823–18829 and
// 18885–18891) consumes the required prefix and evaluates each range when
// its array is unpacked. The leading range and fixed tail need 13 bits.
module top;
  logic [4:0] items[$];
  logic [4:0] fixed_values[0:2];
  logic [2:0] tail;
  logic [15:0] source = 16'b1101_z110_100x_1101;
  int count = 2;
  int reads = 0;

  function automatic int extent();
    ++reads;
    return count;
  endfunction

  initial begin
    {<<4{items with [0 +: extent()], tail}} = source;
    $display("queue=%0d %b,%b tail=%b reads=%0d",
             items.size(), items[0], items[1], tail, reads);
    fixed_values = '{5'b00000, 5'b00000, 5'b10001};
    {<<4{fixed_values with [0 +: extent()], tail}} = source;
    $display("fixed=%b,%b,%b tail=%b reads=%0d",
             fixed_values[0], fixed_values[1], fixed_values[2], tail, reads);
    $finish;
  end
endmodule

// CHECK: queue=2 1100x,z1101 tail=101 reads=1
// CHECK-NEXT: fixed=1100x,z1101,10001 tail=101 reads=2
