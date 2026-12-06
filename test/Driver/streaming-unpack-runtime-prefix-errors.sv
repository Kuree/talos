// RUN: talos --std=1800-2023 -O1 %s -o %t
// RUN: not --status=19 %t +zero 2>&1 | FileCheck %s --check-prefix=ZERO
// RUN: not --status=19 %t +long 2>&1 | FileCheck %s --check-prefix=LONG

// IEEE 1800-2023 11.4.14.3–11.4.14.4 (LRM lines 18823–18828 and
// 18885–18888) requires enough source bits and a valid with range.
module top;
  logic [4:0] items[$] = '{5'b00110};
  logic [2:0] tail = 3'b111;
  logic [15:0] source = 16'b1101_z110_100x_1101;
  int count;

  final $display("after-error=%0d:%b tail=%b", items.size(), items[0], tail);

  initial begin
    count = $test$plusargs("zero") ? 0 : 3;
    {<<4{items with [0 +: count], tail}} = source;
  end
endmodule

// ZERO-DAG: streaming with indexed range has a nonpositive width
// ZERO-DAG: after-error=1:00110 tail=111
// LONG-DAG: streaming with range consumes more bits than the source
// LONG-DAG: after-error=1:00110 tail=111
