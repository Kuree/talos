// The bytecode twin of ref-port-write.sv.
// RUN: %target_clang %target_pic -c %S/Inputs/ref-port-write.c -I%resource_dir/include -o %t.o
// RUN: talos --vpi=full -O1 --execution-tier=bytecode %S/ref-port-write.sv %t.o -o %t.exe
// RUN: %t.exe | FileCheck %S/ref-port-write.sv
