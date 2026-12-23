// RUN: talos --vpi=full -O1 --execution-tier=bytecode %S/anonymous-enum-member-compile.sv -o %t.exe
// RUN: %t.exe | FileCheck %S/anonymous-enum-member-compile.sv
