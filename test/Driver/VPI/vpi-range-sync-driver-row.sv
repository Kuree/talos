// RUN: talos -O3 --vpi=full -emit-llvm %s -o - | FileCheck %s

// The continuous assignment drives `w` through a driver contribution of its
// own (IEEE 1800-2023 6.6.1, lrm-2023.txt:5342), static root 6, stored beside
// the net. Its actor (slot 3) declares writing that root, so the range sync
// copies it after the actor runs, and its owner carries the same write row in
// the revocation table.
// CHECK-DAG: @__talos_aot_static_actor_roots_v1 = {{.*}}{ i32 3, i32 0, i32 8, i32 0, i64 0, i64 0 }, { i32, i32, i32, i32, i64, i64 } { i32 3, i32 2, i32 1, i32 0, i64 0, i64 0 }, { i32, i32, i32, i32, i64, i64 } { i32 3, i32 3, i32 1, i32 0, i64 0, i64 0 }, { i32, i32, i32, i32, i64, i64 } { i32 3, i32 5, i32 2, i32 0, i64 0, i64 8 }, { i32, i32, i32, i32, i64, i64 } { i32 3, i32 6, i32 2, i32 0, i64 0, i64 8 }

module tb;
  bit clk;
  logic [7:0] a = 1, b = 2, q;
  wire [7:0] w;
  assign w = a + b;
  always #5 clk = !clk;
  always @(posedge clk) begin
    a <= a + 1;
    q <= w;
  end
  initial #100 $finish;
endmodule
