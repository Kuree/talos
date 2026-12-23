// RUN: talos -O1 --execution-tier=bytecode %S/implicit-sensitivity-interface-queue.sv -o %t.exe
// RUN: %t.exe | FileCheck %S/implicit-sensitivity-interface-queue.sv
