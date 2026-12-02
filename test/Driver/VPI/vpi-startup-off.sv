// REQUIRES: native-elf
// The driver reads the library's dynamic symbol table without loading it, so a
// library bound immediately to vpi_* routines the compiler lacks is still
// probed.
// RUN: %target_clang -fPIC -shared -nostdlib %S/Inputs/vpi_startup_second.c -I%resource_dir/include -Wl,-soname,libtalos_vpi_second.so -Wl,-z,now -o %t.so
// RUN: not talos --vpi=off %s %t.so -o %t.exe 2>&1 | FileCheck %s

module vpi_top;
endmodule

// CHECK: exports vlog_startup_routines but --vpi=off
