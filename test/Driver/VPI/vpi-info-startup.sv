// REQUIRES: native-elf
// RUN: %target_clang -fPIC -shared -nostdlib %S/Inputs/vpi_info_startup.c -I%resource_dir/include -o %t.so
// RUN: %talos -O0 --vpi=read %s %t.so -o %t.native
// RUN: %t.native +probe=7 final-argument | FileCheck %s

// IEEE 1800-2023 36.10.2 allows only vpi_register_systf() and
// vpi_register_cb() in startup routines. cocotb reads its options with
// vpi_get_vlog_info() there, which reads no model state (H.9.5), so Talos
// answers it as an extension; other routines stay refused.
module top;
  initial $finish;
endmodule

// CHECK: startup info=1 argc=3 last=final-argument lookup-refused=1
