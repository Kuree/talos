// REQUIRES: native-elf
// RUN: %target_clang %target_pic -c %S/Inputs/vpi_info_off.c -I%resource_dir/include -o %t.o
// RUN: %talos -O0 --vpi=off %s %t.o -o %t.native
// RUN: %t.native +UVM_TESTNAME=smoke tail | FileCheck %s

// vpi_get_vlog_info() reads no model state (IEEE 1800-2023 H.9.5), and UVM's
// DPI code reads +UVM_TESTNAME and the other options through it. As an
// extension, Talos answers it in every --vpi mode, including off, where no VPI
// context exists.
module top;
  import "DPI-C" function void show_invocation();
  initial show_invocation();
endmodule

// CHECK: argc=3 product=talos
// CHECK-NEXT: arg1=+UVM_TESTNAME=smoke
// CHECK-NEXT: arg2=tail
