// RUN: talos -O1 --execution-tier=bytecode %S/implicit-sensitivity-selected-object.sv -o %t.exe
// RUN: %t.exe | FileCheck %S/implicit-sensitivity-selected-object.sv
