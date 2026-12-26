// RUN: talos -O0 --vpi=off --two-state %S/design-task-wait-served.sv -o %t
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t > %t.out 2> %t.log
// RUN: FileCheck %S/design-task-wait-served.sv < %t.out
// RUN: FileCheck %S/design-task-wait-served.sv --check-prefix=BATCHES < %t.log
