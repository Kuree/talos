// The bytecode twin of net-modport-drivers.sv.
// RUN: %target_clang %target_pic -c %S/Inputs/net-modport-drivers.c -I%resource_dir/include -o %t.o
// RUN: talos --vpi=full -O1 --execution-tier=bytecode %S/net-modport-drivers.sv %t.o -o %t.exe
// RUN: %t.exe | FileCheck %S/net-modport-drivers.sv
