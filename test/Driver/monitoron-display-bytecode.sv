// RUN: talos -O1 --execution-tier=bytecode %S/monitoron-display.sv -o %t
// RUN: %t > %t.out
// RUN: FileCheck %S/monitoron-display.sv < %t.out
