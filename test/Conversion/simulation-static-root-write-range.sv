// RUN: talos -emit-slang %s | talos-opt --test-talos-native-backend='scheduler=eval' | FileCheck %s

// The runtime compares the bits that its live subscriptions watch with the
// bits that compiled code writes, because an event control is sensitive only
// to the bits of its expression (IEEE 1800-2023 9.4.2, lrm-2023.txt:14750). A
// write row of the actor-root table therefore carries a range: [actor, state,
// flags (1 = read, 2 = write), 0, low bit, width]. Separate ranges of one
// state have a row each. A selection at run time covers the whole state.
// State 4 is `one`, 5 `pair`, 6 `picked`, 7 `part` and 8 `net`.
// CHECK: @__talos_aot_static_actor_roots_v1(
// CHECK-SAME: [[[PAIR:[0-9]+]] : i32, 5 : i32, 2 : i32, 0 : i32, 1, 1], [[[PAIR]] : i32, 5 : i32, 2 : i32, 0 : i32, 4, 2]
// CHECK-SAME: : i32, 6 : i32, 2 : i32, 0 : i32, 0, 8]
// CHECK-SAME: : i32, 7 : i32, 2 : i32, 0 : i32, 0, 8]
// CHECK-SAME: : i32, 8 : i32, 2 : i32, 0 : i32, 5, 2]
// CHECK-SAME: : i32, 4 : i32, 2 : i32, 0 : i32, 3, 1]
// CHECK-SAME: !llvm.array<{{[0-9]+}} x struct<(i32, i32, i32, i32, i64, i64)>>

module top;
  bit clk, en;
  int unsigned index;
  bit [7:0] one, pair, picked, part;
  wire [7:0] net;
  int hits;
  always #5 clk = !clk;
  always @(posedge clk) index++;
  always_comb one[3] = clk & en;
  always @(posedge clk) begin
    pair[1] = en;
    pair[4] = clk;
    pair[5] = en;
  end
  always @(posedge clk) picked[index[2:0]] = en;
  always @(posedge clk) part[index[1:0] +: 2] = {clk, en};
  assign net[6:5] = {clk, en};
  assert property (@(posedge one[0]) index >= 0) hits++;
  assert property (@(posedge pair[0]) index >= 0) hits++;
  assert property (@(posedge picked[0]) index >= 0) hits++;
  assert property (@(posedge part[0]) index >= 0) hits++;
  assert property (@(posedge net[0]) index >= 0) hits++;
  initial #100 $finish;
endmodule
