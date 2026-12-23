// RUN: talos -O1 --execution-tier=bytecode --vpi=off %S/always-comb-written-property-part.sv -o %t.exe
// RUN: %t.exe | FileCheck %S/always-comb-written-property-part.sv
