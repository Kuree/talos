// RUN: %target_clang %target_pic -c %S/Inputs/match-items-constant.c -I%resource_dir/include -o %t.o
// RUN: talos --vpi=full -O1 --execution-tier=bytecode %S/match-items-constant.sv %t.o -o %t.exe
// RUN: %t.exe | FileCheck %S/match-items-constant.sv
