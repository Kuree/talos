// The bytecode twin of unpacked-ports.sv.
// RUN: %target_clang %target_pic -c %S/Inputs/unpacked-ports.c -I%resource_dir/include -o %t.o
// RUN: talos --vpi=full -O1 --execution-tier=bytecode %S/unpacked-ports.sv %t.o -o %t.exe
// RUN: %t.exe +dump=%t.evcd | FileCheck %S/unpacked-ports.sv
// RUN: FileCheck --check-prefix=EVCD %S/unpacked-ports.sv --input-file=%t.evcd
