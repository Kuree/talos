// RUN: talos -O1 --execution-tier=bytecode %S/union-two-state-default.sv -o %t
// RUN: %t | FileCheck %S/union-two-state-default.sv
