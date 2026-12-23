// RUN: %target_clang %target_pic -c %S/Inputs/vpi-port-nested-select.c -I%resource_dir/include -o %t.o
// RUN: talos --vpi=full --execution-tier=bytecode -O1 %S/vpi-port-nested-select.sv %t.o -o %t.exe
// RUN: %t.exe | FileCheck %S/vpi-port-nested-select.sv
