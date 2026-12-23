// RUN: talos -O1 --execution-tier=bytecode %S/ref-port-equivalent-type.sv -o %t.exe
// RUN: %t.exe | FileCheck %S/ref-port-equivalent-type.sv
