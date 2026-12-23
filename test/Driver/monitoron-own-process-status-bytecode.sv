// RUN: talos -O1 --execution-tier=bytecode %S/monitoron-own-process-status.sv -o %t
// RUN: %t | FileCheck %S/monitoron-own-process-status.sv

// The bytecode twin of monitoron-own-process-status.sv (IEEE 1800-2023 21.2.3,
// 9.7), where the calling process is not in the scheduler's list.
