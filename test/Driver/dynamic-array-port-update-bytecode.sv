// RUN: talos -O1 --execution-tier=bytecode %S/dynamic-array-port-update.sv -o %t.exe
// RUN: %t.exe | FileCheck %S/dynamic-array-port-update.sv
