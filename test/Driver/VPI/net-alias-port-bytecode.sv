// The bytecode twin of net-alias-port.sv.
// RUN: %target_clang %target_pic -c %S/Inputs/net-alias-port.c -I%resource_dir/include -o %t.o
// RUN: talos --vpi=full -O1 --execution-tier=bytecode %S/net-alias-port.sv %t.o -o %t.exe
// RUN: %t.exe | FileCheck %S/net-alias-port.sv
