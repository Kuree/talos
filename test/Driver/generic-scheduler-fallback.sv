// RUN: %talos -O3 --vpi=off --mlir-timing --fallback-report=%t.jsonl - -o %t.exe < %S/port-storage-alias.sv 2> %t.log
// RUN: FileCheck %s --input-file=%t.log
// RUN: FileCheck %s --check-prefix=REPORT --input-file=%t.jsonl
// RUN: %t.exe | FileCheck %S/port-storage-alias.sv
// RUN: %talos -O3 --vpi=off --explain-scheduler %S/port-storage-alias.sv -o %t.explained 2>&1 | FileCheck %s --check-prefix=EXPLAIN

// A design the automatic scheduler planned for eval can still fail its closure
// check. The generic scheduler then compiles it from the same inputs, including
// standard input, which cannot be read twice.
// CHECK: note: eval call closure check failed; compiling again with the generic scheduler
// CHECK-NOT: note: eval call closure check failed

// --fallback-report names the call that made the check fail.
// REPORT: {"detail":"generated eval hot closure calls runtime symbol {{talos_rt_[a-z0-9_]+ in .*}}","kind":"aot-disabled",{{.*}}"reason":"generic-scheduler-retry"}

// --explain-scheduler has no words for this reason, so it prints the reason
// itself and what the compiler knows about it.
// EXPLAIN: remark: no fast clock loop for the whole design: generic scheduler retry (generated eval hot closure calls runtime symbol {{talos_rt_.*}})
