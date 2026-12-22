// RUN: talos -O1 --execution-tier=bytecode %S/strobe-call-order.sv -o %t
// RUN: %t > %t.out
// RUN: FileCheck %S/strobe-call-order.sv < %t.out
