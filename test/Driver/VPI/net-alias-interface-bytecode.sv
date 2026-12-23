// The bytecode twin of net-alias-interface.sv.
// RUN: %target_clang %target_pic -c %S/Inputs/net-alias-interface.c -I%resource_dir/include -o %t.o
// RUN: talos --vpi=full -O1 --execution-tier=bytecode %S/net-alias-interface.sv %t.o -o %t.exe
// RUN: %t.exe | FileCheck %S/net-alias-interface.sv
