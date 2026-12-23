// RUN: talos -O1 --execution-tier=bytecode %S/implicit-sensitivity-reassigned-interface.sv -o %t.exe
// RUN: %t.exe | FileCheck %S/implicit-sensitivity-reassigned-interface.sv
