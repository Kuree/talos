// RUN: %target_clang %target_pic -c %S/Inputs/vpi-modport-bit-expression.c -I%resource_dir/include -o %t.o
// RUN: talos --vpi=full --execution-tier=bytecode -O1 %S/vpi-modport-bit-expression.sv %t.o -o %t.exe
// RUN: %t.exe | FileCheck %S/vpi-modport-bit-expression.sv
