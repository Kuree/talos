// The bytecode twin of class-method-static-event.sv.
// RUN: %target_clang %target_pic -c %S/Inputs/class-method-static-event.c -I%resource_dir/include -o %t.o
// RUN: talos --vpi=full -O1 --execution-tier=bytecode %S/class-method-static-event.sv %t.o -o %t.exe
// RUN: %t.exe | FileCheck %S/class-method-static-event.sv
