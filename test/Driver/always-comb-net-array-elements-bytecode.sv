// RUN: talos -O1 --execution-tier=bytecode %S/always-comb-net-array-elements.sv -o %t
// RUN: %t | FileCheck %S/always-comb-net-array-elements.sv
