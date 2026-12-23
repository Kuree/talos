// RUN: talos -O1 --execution-tier=bytecode %S/pass-switch-array-terminals.sv -o %t.exe
// RUN: %t.exe | FileCheck %S/pass-switch-array-terminals.sv
