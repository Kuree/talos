// RUN: talos -O0 --vpi=off -DUNSERVED %S/design-task-wait-served.sv -o %t
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t > %t.out 2> %t.log
// RUN: FileCheck %s < %t.out
// RUN: FileCheck %s --check-prefix=BATCHES < %t.log

// One more process waits for a clock edge with a condition, from 505 to 1285
// (IEEE 1800-2023 9.4.2.3). Such a wait is not proven, so the runtime commits
// all registers on these 78 edges, and only on these.
// Compiled code has staged the assignments by <= of the edge at 505 before the
// forked processes begin their waits: each of these still ends (4.4, 9.4.2).
// CHECK: 505 high 00000000
// CHECK: 505 middle 00000000
// CHECK: 505 rise 00000000
// CHECK: 505 fall 00000000
// CHECK-NOT: bit 4
// CHECK: 1285 iff 128
// CHECK: 4000 end 144 14110044
// BATCHES: aot_nba_batches=322
