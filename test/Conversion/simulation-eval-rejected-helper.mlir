// RUN: not talos-opt %s --materialize-native-eval-group-bodies --mlir-print-ir-after-failure --mlir-print-op-generic=false 2>&1 | FileCheck %s

// A private helper need not exist when the driver rebuilds the design.
// Exclude each activation that reaches it, including the original of a
// selected variant. The third activation remains direct.
// CHECK: llvm.func @first() attributes {{.*}}schedule.eval.closure_rejected
// CHECK: llvm.func @second() attributes {{.*}}schedule.eval.closure_rejected
// CHECK: llvm.func @third() attributes
// CHECK-NOT: schedule.eval.closure_rejected
// CHECK: llvm.return
module attributes {schedule.eval.generated, schedule.eval.closure_retry_allowed} {
  llvm.func @talos_rt_forbidden()
  llvm.func @first() attributes {schedule.eval.role = #schedule.eval_role<eval_body>} {
    llvm.call @helper() : () -> ()
    llvm.return
  }
  llvm.func @second() attributes {schedule.eval.role = #schedule.eval_role<eval_body>} {
    llvm.return
  }
  llvm.func @third() attributes {schedule.eval.role = #schedule.eval_role<eval_body>} {
    llvm.return
  }
  llvm.func @selected() attributes {schedule.eval.four_state_source = @second} {
    llvm.call @helper() : () -> ()
    llvm.return
  }
  llvm.func @helper() {
    llvm.call @helper() : () -> ()
    llvm.call @talos_rt_forbidden() : () -> ()
    llvm.return
  }
  llvm.func @root() attributes {schedule.eval.call_closure_root} {
    llvm.call @first() : () -> ()
    llvm.call @selected() : () -> ()
    llvm.call @third() : () -> ()
    llvm.return
  }
}
