// RUN: talos -O1 --execution-tier=bytecode %S/implicit-wait-container-argument.sv -o %t.exe
// RUN: %t.exe | FileCheck %S/implicit-wait-container-argument.sv
