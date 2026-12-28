// RUN: talos-opt %S/simulation-eval-word-sweep-handoffs.mlir --pass-pipeline='builtin.module(test-talos-edit-attributes{has=test.priority erase},test-talos-edit-attributes{has=test.deferred set="{resume_region = 3 : i32}"},test-talos-replicate,simulation.design(simulation.func(talos-sim-thread-process-cfg),talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines)' -o %t.deferred.mlir 2> %t.deferred.trace
// RUN: FileCheck %s --check-prefix=DEFERRED < %t.deferred.mlir
// RUN: FileCheck %s --check-prefix=DEFERRED-PLAN < %t.deferred.trace

// IEEE 1800-2023 4.4.2.3: deferred owners run after all Active owners.
// DEFERRED-PLAN: talos eval owner: bit=128 {{.*}} group=- {{.*}}{{$}}
// DEFERRED-PLAN-NEXT: talos eval owner: bit=129 {{.*}} deferred{{$}}

// Word 2 holds ordinary owner 128 and deferred owner 129. Check the
// ordinary prefix before descending so a clock alone goes straight to
// the Inactive cut, without clearing its summary (IEEE 1800-2023 4.5).
// DEFERRED-LABEL: llvm.func @__talos_eval_dispatch_v1(
// DEFERRED: %[[SET:.*]] = llvm.mlir.addressof @__talos_aot_model_ingress_v1
// DEFERRED: llvm.return
// DEFERRED: %[[LAST:.*]] = llvm.getelementptr %[[SET]][16]
// DEFERRED-NEXT: %[[WORD:.*]] = llvm.load %[[LAST]]
// DEFERRED-NEXT: %[[ONE:.*]] = llvm.mlir.constant(1 : i64)
// DEFERRED-NEXT: %[[TAIL:.*]] = llvm.and %[[WORD]], %[[ONE]]
// DEFERRED-NEXT: %[[INDEX:.*]] = llvm.getelementptr %[[SET]][24]
// DEFERRED-NEXT: %[[DIRTY:.*]] = llvm.load %[[INDEX]]
// DEFERRED-NEXT: %[[THREE:.*]] = llvm.mlir.constant(3 : i64)
// DEFERRED-NEXT: %[[PREFIX:.*]] = llvm.and %[[DIRTY]], %[[THREE]]
// DEFERRED-NEXT: %[[ANY:.*]] = llvm.or %[[TAIL]], %[[PREFIX]]
// DEFERRED: %[[ORDINARY:.*]] = llvm.icmp "ne" %[[ANY]],
// DEFERRED-NEXT: llvm.cond_br %[[ORDINARY]], ^{{bb[0-9]+}}, ^[[CUT:bb[0-9]+]]
// DEFERRED: llvm.switch %[[DEFERRED_BIT:.*]] : i64, ^{{bb[0-9]+}} [
// DEFERRED-NEXT: 129: ^
// DEFERRED-NEXT: ]
// DEFERRED: ^[[CUT]]:
// DEFERRED: %[[INACTIVE:.*]] = llvm.mlir.constant(2 : i64)
// DEFERRED: %[[PENDING:.*]] = llvm.and %{{.*}}, %[[INACTIVE]]
// DEFERRED: %[[LEAF:.*]] = llvm.load %{{.*}} -> i64
// DEFERRED: %[[LIVE:.*]] = llvm.icmp "ne" %[[LEAF]],
// DEFERRED-NEXT: llvm.cond_br %[[LIVE]], ^{{bb[0-9]+}}({{.*}}), ^{{bb[0-9]+}}(
// DEFERRED-NOT: "llvm.intr.cttz"(%[[LEAF]])
// DEFERRED: "llvm.intr.cttz"(%[[PENDING]])
// DEFERRED: llvm.call @talos_rt_v1_scheduler_termination_requested(
// DEFERRED-LABEL: llvm.func @__talos_eval_dispatch_v1.word_2(
// DEFERRED: llvm.mlir.constant(1 : i64)
// DEFERRED-NOT: llvm.mlir.constant(2 : i64)
// DEFERRED-NOT: llvm.func
// DEFERRED: llvm.call @__talos_eval_path_dispatch_v1_{{[0-9]+}}(%arg0)
// DEFERRED-NOT: llvm.mlir.constant(2 : i64)
// DEFERRED: llvm.func
