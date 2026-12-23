// RUN: talos -O1 --execution-tier=bytecode %S/clocking-monitor-default-skew.sv -o %t
// RUN: %t | FileCheck %S/clocking-monitor-default-skew.sv
