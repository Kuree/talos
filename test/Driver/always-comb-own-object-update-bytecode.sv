// RUN: talos -O1 --execution-tier=bytecode %S/always-comb-own-object-update.sv -o %t.exe
// RUN: %t.exe | FileCheck %S/always-comb-own-object-update.sv
