// RUN: talos -O1 --execution-tier=bytecode %S/always-comb-callee-replaces-handle.sv -o %t.exe
// RUN: %t.exe | FileCheck %S/always-comb-callee-replaces-handle.sv
