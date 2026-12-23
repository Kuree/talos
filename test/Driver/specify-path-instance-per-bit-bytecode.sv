// RUN: talos -O1 --execution-tier=bytecode %S/specify-path-instance-per-bit.sv -o %t
// RUN: %t | FileCheck %S/specify-path-instance-per-bit.sv
