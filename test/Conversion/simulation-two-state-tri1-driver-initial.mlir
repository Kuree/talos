// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s

// IEEE 1800-2023 6.6.5, 14.16.2: in two states, the contribution of a driver
// that has not driven yet, such as a clocking output's, starts at the value of
// the pull of a tri1 net, so that a first drive of 0 is a change. That holds
// for driver 0 (state bits 24 to 27) and for the bits of driver 1 on the wire
// that connect to the tri1 net (33 and 34). Other contributions start at 0.
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  native.two_state
} {
  simulation.design @two_state_tri1 {
    simulation.scope.decl 0
    simulation.net.decl 0 in 0 : !simulation.logic<4> design <{resolution_kind = 6 : i32}>
    simulation.net.decl 1 in 0 : !simulation.logic<4> design
    simulation.net.decl 2 in 0 : !simulation.logic<4> design <{resolution_kind = 5 : i32}>
    simulation.net.connect.decl 0 in 0 0[0] to 1[1] width 2 reversed = false rhs_dominates = false
    simulation.driver.decl 0 in 0 drives 0 : !simulation.logic<4> design
    simulation.driver.decl 1 in 0 drives 1 : !simulation.logic<4> design
    simulation.driver.decl 2 in 0 drives 2 : !simulation.logic<4> design
  }
}

// CHECK: llvm.mlir.global internal constant @__talos_state_initializers_v1(dense<[0, 4, 1, 0, 9, 2, 1, 0, 24, 4, 1, 0, 33, 2, 1, 0]> : tensor<16xi64>)
