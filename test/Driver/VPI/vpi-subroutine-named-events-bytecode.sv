// RUN: %target_clang %target_pic -c %S/Inputs/vpi-subroutine-named-events.c -I%resource_dir/include -o %t.o
// RUN: talos --top=top --vpi=full --execution-tier=bytecode -O1 %s %t.o -o %t.exe
// RUN: %t.exe | FileCheck %S/Inputs/vpi-subroutine-named-events.c --match-full-lines

`include "Inputs/vpi-subroutine-named-events.svh"
