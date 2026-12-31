// RUN: talos -O0 --execution-tier=bytecode --vpi=off %S/always-comb-written-property.sv -o %t.exe
// RUN: %t.exe | FileCheck %S/always-comb-written-property.sv
