// RUN: talos -O1 --execution-tier=bytecode %S/implicit-wait-other-container-writes.sv -o %t.exe
// RUN: %t.exe | FileCheck %S/implicit-wait-other-container-writes.sv
