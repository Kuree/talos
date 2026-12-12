// RUN: talos -O3 --vpi=full -emit-llvm %s -o - | FileCheck %s

// A concurrent assertion reads sampled values (IEEE 1800-2023 16.5.1,
// lrm-2023.txt:25485) through Preponed snapshots the actor-root table does
// not scope, so its actor stays unscoped for VPI writes. Its own writes are
// complete: its scope record carries WRITES_COMPLETE (4 | 16), and the range
// sync copies only its WRITE rows after it runs. The other actors are
// complete (8).
// CHECK: @{{.*}}__talos_aot_static_actor_roots_v1 = {{.*}}{ i32 0, i32 0, i32 8, i32 0, i64 0, i64 0 }
// CHECK-SAME: { i32 1, i32 0, i32 8, i32 0, i64 0, i64 0 }
// CHECK-SAME: { i32 2, i32 0, i32 8, i32 0, i64 0, i64 0 }
// CHECK-SAME: { i32 3, i32 0, i32 20, i32 0, i64 0, i64 0 }
// CHECK-SAME: { i32 4, i32 0, i32 8, i32 0, i64 0, i64 0 }

module tb;
  bit clk;
  logic a = 0, b = 0;
  always #5 clk = !clk;
  always @(posedge clk) begin
    a <= !a;
    b <= a;
  end
  assert property (@(posedge clk) a |=> b);
  initial #100 $finish;
endmodule
