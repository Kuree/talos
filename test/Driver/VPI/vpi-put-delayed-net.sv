// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O1 --vpi=full %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s

// IEEE 1800-2023 38.34: "When vpi_put_value() is called for an object of type
// vpiNet or vpiNetBit, and with modes of vpiInertialDelay, vpiTransportDelay,
// vpiPureTransportDelay, or vpiNoDelay, the value supplied overrides the
// resolved value of the net. This value shall remain in effect until one of
// the drivers of the net changes value." The put made at t=1 lands at t=3 and
// reaches the net's reader. A driver assigned its old value at t=10 leaves it
// in place; the driver's change at t=15 resolves the net again. Bytecode
// resolves nets on another path: vpi-put-delayed-net-bytecode.test.
// CHECK: t=1 put w=aa error=0
// CHECK-NEXT: t=2 w=11 reader=11
// CHECK-NEXT: t=4 w=aa reader=aa
// CHECK-NEXT: t=11 w=aa reader=aa
// CHECK-NEXT: t=16 w=22 reader=22

//--- design.sv
module top;
  logic [7:0] r = 8'h11;
  wire [7:0] w = r;
  wire [7:0] reader = w;
  initial begin
    #2 $display("t=2 w=%h reader=%h", w, reader);
    #2 $display("t=4 w=%h reader=%h", w, reader);
    #6 r = 8'h11;
    #1 $display("t=11 w=%h reader=%h", w, reader);
    #4 r = 8'h22;
    #1 $display("t=16 w=%h reader=%h", w, reader);
    $finish;
  end
endmodule

//--- plugin.c
#include "vpi_user.h"
#include <assert.h>
#include <stdio.h>

static PLI_INT32 put(p_cb_data unused) {
  (void)unused;
  vpiHandle net = vpi_handle_by_name("top.w", 0);
  assert(vpi_get(vpiType, net) == vpiNet);
  s_vpi_value value = {vpiIntVal, {0}};
  value.value.integer = 0xaa;
  s_vpi_time delay = {vpiSimTime, 0, 2, 0};
  vpi_put_value(net, &value, &delay, vpiInertialDelay);
  printf("t=1 put w=aa error=%d\n", vpi_chk_error(0));
  return 0;
}

static void startup(void) {
  s_vpi_time time = {vpiSimTime, 0, 1, 0};
  s_cb_data callback = {cbAfterDelay, put, 0, &time, 0, 0, 0};
  assert(vpi_register_cb(&callback));
}
void (*vlog_startup_routines[])(void) = {startup, 0};
