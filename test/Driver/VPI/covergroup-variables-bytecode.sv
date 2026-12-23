// The bytecode twin of covergroup-variables.sv.
// RUN: %target_clang %target_pic -c %S/Inputs/covergroup-variables.c -I%resource_dir/include -o %t.o
// RUN: talos --vpi=full -O1 --execution-tier=bytecode %S/covergroup-variables.sv %t.o -o %t.exe
// RUN: %t.exe | FileCheck %S/covergroup-variables.sv
