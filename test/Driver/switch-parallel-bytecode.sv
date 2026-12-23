// RUN: talos -O1 --execution-tier=bytecode %S/switch-parallel.sv -o %t.exe
// RUN: %t.exe | FileCheck %S/switch-parallel.sv
