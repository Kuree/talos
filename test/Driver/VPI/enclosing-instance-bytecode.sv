// The bytecode twin of enclosing-instance.sv.
// RUN: %target_clang %target_pic -c %S/Inputs/enclosing-instance.c -I%resource_dir/include -o %t.o
// RUN: talos --vpi=full -O1 --execution-tier=bytecode %S/enclosing-instance.sv %t.o -o %t.exe
// RUN: %t.exe | FileCheck %S/enclosing-instance.sv
