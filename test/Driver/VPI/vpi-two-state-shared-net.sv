// RUN: %split-file %s %t
// RUN: %target_clang %target_pic -c %t/vpi.c -I%resource_dir/include -o %t/vpi.o
// RUN: talos --std=1800-2023 --top=top --vpi=full -O3 --two-state %t/design.sv %t/vpi.o -o %t/native.exe
// RUN: %t/native.exe | FileCheck %s
// RUN: talos --std=1800-2023 --top=top --vpi=full -O3 --two-state --execution-tier=bytecode %t/design.sv %t/vpi.o -o %t/bc.exe
// RUN: %t/bc.exe | FileCheck %s

// With --two-state, plain shared nets resolve as bitwise OR while retaining
// their declared SystemVerilog net types in VPI (vpiNetType, vpiResolvedNetType)
// and supporting --vpi=full deposit, force, and release writes.

//--- vpi.c
#include <stdio.h>
#include "vpi_user.h"

void check_types(void) {
  vpiHandle w = vpi_handle_by_name((PLI_BYTE8 *)"top.w", 0);
  vpiHandle t0 = vpi_handle_by_name((PLI_BYTE8 *)"top.t0", 0);
  vpiHandle t1 = vpi_handle_by_name((PLI_BYTE8 *)"top.t1", 0);
  printf("types w=%d/%d t0=%d/%d t1=%d/%d\n",
         vpi_get(vpiNetType, w), vpi_get(vpiResolvedNetType, w),
         vpi_get(vpiNetType, t0), vpi_get(vpiResolvedNetType, t0),
         vpi_get(vpiNetType, t1), vpi_get(vpiResolvedNetType, t1));
  fflush(stdout);
}

void vpi_put_hex(const char *name, const char *bin, int flags) {
  vpiHandle h = vpi_handle_by_name((PLI_BYTE8 *)name, 0);
  s_vpi_value v;
  v.format = vpiBinStrVal;
  v.value.str = (PLI_BYTE8 *)bin;
  vpi_put_value(h, &v, 0, flags);
}

//--- design.sv
module top;
  logic e1 = 1, e2 = 0;
  logic [3:0] d1 = 4'h6, d2 = 4'hc;
  wire [3:0] w;
  tri0 [3:0] t0;
  tri1 [3:0] t1;

  assign w = e1 ? d1 : 'z;
  assign w = e2 ? d2 : 'z;
  assign t0 = e1 ? d1 : 'z;
  assign t0 = e2 ? d2 : 'z;
  assign t1 = e1 ? d1 : 'z;
  assign t1 = e2 ? d2 : 'z;

  import "DPI-C" context function void check_types();
  import "DPI-C" context function void vpi_put_hex(
      input string name, input string bin, input int flags);

  initial begin
    #1 check_types();
    // CHECK: types w=1/1 t0=5/5 t1=6/6
    $display("init w=%h t0=%h t1=%h", w, t0, t1);
    // CHECK: init w=6 t0=6 t1=6

    // Deposit (vpiNoDelay = 1) overrides resolved value until a driver changes.
    vpi_put_hex("top.w", "1001", 1);
    vpi_put_hex("top.t0", "1010", 1);
    #0 $display("dep w=%h t0=%h", w, t0);
    // CHECK: dep w=9 t0=a

    // Changing a driver re-evaluates plain OR resolution (6 | c = e).
    e2 = 1;
    #1 $display("re w=%h t0=%h t1=%h", w, t0, t1);
    // CHECK: re w=e t0=e t1=e

    // Force (vpiForceFlag = 5) and release (vpiReleaseFlag = 6).
    vpi_put_hex("top.w", "0011", 5);
    #1 $display("frc w=%h", w);
    // CHECK: frc w=3
    vpi_put_hex("top.w", "0000", 6);
    #1 $display("rel w=%h", w);
    // CHECK: rel w=e
    $finish;
  end
endmodule
