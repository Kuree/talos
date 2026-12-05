// RUN: timeout 600 %target_clang %target_pic -c %S/Inputs/vpi-expect.c -I%resource_dir/include -o %t.o
// RUN: timeout 600 talos --top=top --vpi=full --execution-tier=bytecode -O1 %s %t.o -o %t.exe
// RUN: timeout 300 %t.exe | FileCheck %S/Inputs/vpi-expect.c --match-full-lines

`include "Inputs/vpi-expect.svh"
