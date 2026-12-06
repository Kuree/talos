// RUN: talos --std=1800-2023 -O1 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 11.4.14.3–11.4.14.4 (LRM lines 18823–18829 and
// 18885–18894) consumes the prefix requested by the targets. The queue
// has a dynamic size, and the with range specifies exactly two elements.
module top;
  logic [4:0] items[$] = '{5'b00000};
  logic [2:0] tail;
  int count = 1;
  logic [15:0] source = 16'b1101_00xz_0111_1101;

  initial begin
    {<<4{tail, items with [0 +: 2]}} = source;
    $display("queue=%0d %b,%b tail=%b", items.size(), items[0], items[1], tail);
    // A runtime prefix of eight bits has two complete four-bit slices.
    {<<4{items with [0 +: count], tail}} = source;
    $display("divisible=%0d %b,%b tail=%b", items.size(), items[0], items[1],
             tail);
    $finish;
  end
endmodule

// CHECK: queue=2 1100x,z1101 tail=101
// CHECK-NEXT: divisible=2 00xz1,z1101 tail=101
