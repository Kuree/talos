// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s --check-prefix=NATIVE
// RUN: talos-opt %s --encode-talos-sim-to-bytecode='vpi=off' | FileCheck %s --check-prefix=BYTECODE
// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines \
// RUN:   | talos-translate --mlir-to-llvmir | opt -S -passes=verify -o /dev/null

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @semaphore {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "top.root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "top.worker"

    simulation.func @root(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %worker = simulation.spawn @worker(%ctx) :
          !simulation.context -> !simulation.process
      simulation.return
    }

    simulation.func @worker(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
      %zero = arith.constant 0 : i32
      %one = arith.constant 1 : i32
      %semaphore = simulation.semaphore.create %zero :
          (i32) -> !simulation.semaphore
      %null = simulation.managed.null : !simulation.semaphore
      %is_null = simulation.semaphore.equal %semaphore, %null
      cf.cond_br %is_null, ^done, ^put
    ^put:
      simulation.semaphore.put %semaphore, %one :
          (!simulation.semaphore, i32) -> ()
      cf.br ^attempt(%semaphore : !simulation.semaphore)
    ^attempt(%candidate: !simulation.semaphore):
      %success = simulation.semaphore.try_get %candidate, %one :
          (!simulation.semaphore, i32) -> i1
      cf.cond_br %success, ^done, ^wait(%candidate : !simulation.semaphore)
    ^wait(%waiting: !simulation.semaphore):
      simulation.suspend.semaphore %one from %waiting to ^done :
          !simulation.semaphore
    ^done:
      simulation.return
    }
  }
}

// NATIVE-DAG: llvm.func @talos_rt_v1_semaphore_create
// NATIVE-DAG: llvm.func @talos_rt_v1_semaphore_put
// NATIVE-DAG: llvm.func @talos_rt_v1_semaphore_try_get
// NATIVE-LABEL: llvm.func @worker
// NATIVE: llvm.call @talos_rt_v1_semaphore_create
// NATIVE: llvm.icmp "eq" {{.*}} : i64
// NATIVE: llvm.call @talos_rt_v1_semaphore_put
// NATIVE: llvm.call @talos_rt_v1_semaphore_try_get
// NATIVE: llvm.store {{.*}} : i32, !llvm.ptr

// BYTECODE: runtime.bytecode_image = array<i8:
