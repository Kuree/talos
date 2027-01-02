// RUN: talos -emit-talos %s | talos-opt --test-talos-native-backend='scheduler=auto vpi=full sim-opt-level=3' | FileCheck %s

// IEEE 1800-2023 9.4.2: a change wakes a waiting process once. The two
// clocked processes share one body, so a store in it has no single source
// process. The body raises the ready bits of the compiled readers of `pin`
// itself; the call that remains for the finite reader must say so (an owned
// transition without an actor), as the clock edge of the loop does (a periodic
// transition). Otherwise the runtime would wake the compiled readers again.
module top;
  bit clk, pin;
  int a, writers, hi, lo, pass, finite;
  always
    #5 clk = !clk;
  always @(posedge clk)
    a <= a + 1;
  always @(posedge clk) begin
    pin = ~pin;
    writers <= writers + 1;
  end
  always @(posedge pin)
    hi <= hi + 1;
  always @(negedge pin)
    lo <= lo + 1;
  initial
    #1 repeat(2) begin
      @(posedge pin);
      finite++;
    end
  assert property (@(posedge clk) 1 |=> 1)
    pass++;
  initial
    #82 $finish;
endmodule

// CHECK-LABEL: llvm.func @__talos_fused_{{[0-9_]+}}.__talos_eval_body_{{[0-9]+}}.__talos_clean.__talos_two_state_0(
// CHECK-DAG: %[[INGRESS:[a-zA-Z0-9_]+]] = llvm.mlir.addressof @__talos_aot_model_ingress_v1
// CHECK-DAG: %[[SHARED:[a-zA-Z0-9_]+]] = llvm.mlir.constant(-1 : i32)
// CHECK: %[[PREV:[a-zA-Z0-9_]+]] = llvm.load %[[INGRESS]] {alignment = 8 : i64} : !llvm.ptr -> i64
// CHECK-NEXT: %[[READY:[a-zA-Z0-9_]+]] = llvm.or %[[PREV]],
// CHECK-NEXT: llvm.store %[[READY]], %[[INGRESS]]
// CHECK-NEXT: llvm.call @talos_rt_v1_scheduler_static_transition_owned(%{{[^,]+}}, %[[SHARED]], {{.*}}) {schedule.eval.runtime_routed_publication}
// CHECK: llvm.call @talos_rt_v1_scheduler_periodic_transition({{.*}}) : (!llvm.ptr, i32, i64, i64, i64) -> ()
