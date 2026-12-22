// RUN: %target_clang %target_pic -c %S/Inputs/vpi-static-event-formal.c -I%resource_dir/include -o %t.o
// RUN: talos --vpi=full --execution-tier=bytecode -O1 %S/vpi-static-event-formal.sv %t.o -o %t.exe
// RUN: %t.exe | FileCheck %S/Inputs/vpi-static-event-formal.c
