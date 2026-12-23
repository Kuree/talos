// The bytecode twin of ref-port-actual.sv.
// RUN: %target_clang %target_pic -c %S/Inputs/ref-port-actual.c -I%resource_dir/include -o %t.o
// RUN: talos --vpi=full -O1 --execution-tier=bytecode %S/ref-port-actual.sv %t.o -o %t.exe
// RUN: %t.exe | FileCheck %S/ref-port-actual.sv
