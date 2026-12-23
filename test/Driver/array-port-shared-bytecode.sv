// RUN: talos --top=top -O1 --execution-tier=bytecode %S/array-port-shared.sv -o %t.exe
// RUN: %t.exe | FileCheck %S/array-port-shared.sv
