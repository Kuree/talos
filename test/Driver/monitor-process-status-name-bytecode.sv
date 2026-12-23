// RUN: talos -O1 --execution-tier=bytecode %S/monitor-process-status-name.sv -o %t
// RUN: %t | FileCheck %S/monitor-process-status-name.sv

// The bytecode twin of monitor-process-status-name.sv.
