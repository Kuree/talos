// RUN: %talos -O3 --vpi=off --mlir-timing --fallback-report=%t.jsonl - -o %t.exe < %S/port-storage-alias.sv 2> %t.log
// RUN: FileCheck %s --input-file=%t.log
// RUN: FileCheck %s --check-prefix=REPORT --input-file=%t.jsonl
// RUN: %t.exe | FileCheck %S/port-storage-alias.sv
// RUN: %talos -O3 --vpi=off --explain-scheduler %S/port-storage-alias.sv -o %t.explained 2>&1 | FileCheck %s --check-prefix=EXPLAIN --allow-empty

// A guarded port read (IEEE 1800-2023 10.6.2) leaves a runtime call in
// two generated bodies. Auto replans from the same standard input with
// those bodies at checkpoints and keeps the other executors.
// CHECK: note: eval call closure check failed; replanning with runtime checkpoints
// CHECK: talos eval executor inventory: tier1=3 tier2=0 runtime_checkpoints=2
// CHECK-NOT: compiling again with the generic scheduler
// REPORT: "detail":"generated eval hot closure calls runtime symbol talos_rt_v1_static_specialization_guard
// REPORT-NOT: generic-scheduler-retry
// EXPLAIN-NOT: generic scheduler retry
