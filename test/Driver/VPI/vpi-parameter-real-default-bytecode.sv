// RUN: %target_clang %target_pic -c %S/Inputs/vpi-parameter-real-default.c -I%resource_dir/include -o %t.o
// RUN: talos --vpi=full --execution-tier=bytecode -O1 %S/vpi-parameter-real-default.sv %t.o -o %t.exe
// RUN: %t.exe | FileCheck %S/Inputs/vpi-parameter-real-default.c
