// RUN: talos -O1 --execution-tier=bytecode %S/disable-procedural-assertion.sv -o %t.exe
// RUN: %t.exe | FileCheck %S/disable-procedural-assertion.sv
