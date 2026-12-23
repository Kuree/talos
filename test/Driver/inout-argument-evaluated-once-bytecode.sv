// RUN: %target_clang %target_pic -c \
// RUN:   %S/Inputs/inout-argument-evaluated-once.c -I%resource_dir/include -o %t.o
// RUN: talos -O1 --execution-tier=bytecode %S/inout-argument-evaluated-once.sv %t.o -o %t.exe
// RUN: %t.exe | FileCheck %S/inout-argument-evaluated-once.sv
