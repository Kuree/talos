// RUN: talos -O3 --vpi=off --debug-check-wakeups %S/design-task-wait-served.sv -o %t
// RUN: %t > %t.out
// RUN: FileCheck %S/design-task-wait-served.sv < %t.out

// The check looks at each wait when it begins, and at each commit by <= that
// the waits see. It has nothing to report here (IEEE 1800-2023 9.4.2).
