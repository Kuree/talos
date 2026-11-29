// RUN: talos -emit-slang %s | talos-opt --test-talos-native-backend='scheduler=auto sim-opt-level=3' | FileCheck %s

// IEEE 1800-2023 6.16: a clocked process concatenates a string in generated
// eval code. The runtime enters no managed scope around generated eval code,
// so the eval body holds a GC lane slot, acquires the lane right before its
// first allocation, and releases it on every return when it acquired one; it
// never asks for the current lane itself.
module eval_string_lane;
  logic clk = 0;
  logic [7:0] a = 0;
  string s = "";
  always #5 clk = ~clk;
  always @(posedge clk) begin
    a <= a + 8'd1;
    if (a[0]) s = {s, "abcdefgh"};
  end
endmodule

// CHECK-LABEL: llvm.func @unit_{{[0-9]+}}.__talos_eval_body_0(
// CHECK: %[[LANE:.*]] = llvm.alloca %{{.*}} x !llvm.ptr
// CHECK-NEXT: %[[ENTERED:.*]] = llvm.alloca %{{.*}} x i8
// CHECK-NEXT: llvm.store %[[NULL:.*]], %[[LANE]]
// CHECK-NOT: talos_rt_v1_gc_current_lane
// CHECK: %[[HELD:.*]] = llvm.load %[[LANE]]
// CHECK-NEXT: %[[IDLE:.*]] = llvm.icmp "eq" %[[HELD]], %[[NULL]]
// CHECK-NEXT: llvm.cond_br %[[IDLE]], ^[[EXIT:bb[0-9]+]], ^[[LEAVE:bb[0-9]+]]
// CHECK-NEXT: ^[[LEAVE]]:
// CHECK-NEXT: %[[WAS:.*]] = llvm.load %[[ENTERED]]
// CHECK-NEXT: llvm.call @talos_rt_v1_gc_eval_lane_release(%[[HELD]], %[[WAS]])
// CHECK-NEXT: llvm.br ^[[EXIT]]
// CHECK-NEXT: ^[[EXIT]]:
// CHECK-NEXT: llvm.return
// CHECK: %[[ACQUIRED:.*]] = llvm.call @talos_rt_v1_gc_eval_lane_acquire(%{{.*}}, %[[LANE]], %[[ENTERED]])
// CHECK: llvm.call @talos_rt_v1_string_create(%[[ACQUIRED]],
// CHECK: %[[AGAIN:.*]] = llvm.call @talos_rt_v1_gc_eval_lane_acquire(%{{.*}}, %[[LANE]], %[[ENTERED]])
// CHECK: llvm.call @talos_rt_v1_string_concat_many(%[[AGAIN]],
// CHECK-NOT: talos_rt_v1_gc_current_lane
// CHECK: }
