// RUN: talos -O1 --execution-tier=bytecode %S/implicit-sensitivity-virtual-interface-array.sv -o %t.exe
// RUN: %t.exe | FileCheck %S/implicit-sensitivity-virtual-interface-array.sv
