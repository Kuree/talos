// RUN: talos -emit-slang %s | talos-opt --test-talos-native-backend='scheduler=auto vpi=full sim-opt-level=3' | FileCheck %s

// The assertion makes the generated clock loop share its slots with the
// runtime, which enters such a loop while an owner is revoked. An edge that
// makes a process ready then goes to the dispatcher, whose mixed form tests
// each owner: only without a revoked owner may the loop call the body merged
// from the two clocked processes directly.
module top;
  bit clk, pin;
  int edges, writes, passes;
  always #5 clk = !clk;
  always @(posedge clk) edges <= edges + 1;
  always @(posedge clk) begin
    pin = 1;
    writes <= writes + 1;
  end
  assert property (@(posedge clk) 1 |=> 1) passes++;
  initial #32 $finish;
endmodule

// CHECK-LABEL: llvm.func @__talos_aot_schedule_run_v1(
// CHECK: %[[TABLE:.*]] = llvm.mlir.addressof @__talos_eval_revoked_owners_v1
// CHECK: %[[WORD:.*]] = llvm.load %[[TABLE]]
// CHECK-NEXT: %[[BITS:.*]] = llvm.and %[[WORD]], %{{.*}} : i64
// CHECK-NEXT: %[[REVOKED:.*]] = llvm.icmp "ne" %[[BITS]], %{{.*}} : i64
// CHECK-NEXT: %[[GUARDED:.*]] = llvm.and %{{.*}}, %[[REVOKED]] : i1
// CHECK-NEXT: llvm.cond_br %[[GUARDED]], ^[[DISPATCH:bb[0-9]+]], ^[[DIRECT:bb[0-9]+]]
// CHECK-NEXT: ^[[DISPATCH]]:
// CHECK-NEXT: llvm.call @__talos_eval_dispatch_v1(
// CHECK: ^[[DIRECT]]:
// CHECK: llvm.call @__talos_direct_fragment_2_2.__talos_execute.two_state(
