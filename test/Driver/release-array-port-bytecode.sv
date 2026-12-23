// RUN: talos -O1 --execution-tier=bytecode %S/release-array-port.sv -o %t.exe
// RUN: %t.exe | FileCheck %S/release-array-port.sv
