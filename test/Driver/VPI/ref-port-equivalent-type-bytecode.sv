// RUN: %target_clang %target_pic -c %S/Inputs/ref-port-equivalent-type.c -I%resource_dir/include -o %t.o
// RUN: talos --vpi=full -O1 --execution-tier=bytecode %S/ref-port-equivalent-type.sv %t.o -o %t.exe
// RUN: %t.exe | FileCheck %S/ref-port-equivalent-type.sv
