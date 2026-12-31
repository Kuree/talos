// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O3 --vpi=full %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s
// RUN: talos -O3 --vpi=full --execution-tier=bytecode %t/design.sv %t/plugin.so -o %t/bc
// RUN: %t/bc | FileCheck %s

// Only pure transport retains the rise due at 12 (38.34).
// CHECK: 001

//--- design.sv
`timescale 1ns/1ns
module dut(input wire c, output logic a=0,b=0,d=0);
  always @(posedge c) begin a=1; b=1; d=1; end
  specify
    (c=>a)=7;
    (c=>b)=7;
    (c=>d)=7;
  endspecify
endmodule
module top;
  bit c;
  wire a,b,d;
  dut u(c,a,b,d);
  initial begin
    #5 c=1;
    #8 $display("%b%b%b",a,b,d);
  end
endmodule

//--- plugin.c
#include "vpi_user.h"
#include <assert.h>

static PLI_INT32 put(p_cb_data unused) {
  (void)unused;
  const char *names[] = {"top.u.a", "top.u.b", "top.u.d"};
  int modes[] = {vpiInertialDelay, vpiTransportDelay, vpiPureTransportDelay};
  s_vpi_value value = {vpiIntVal, {0}};
  s_vpi_time time = {vpiSimTime, 0, 2, 0};
  for (int i = 0; i < 3; ++i) {
    vpiHandle h = vpi_handle_by_name((PLI_BYTE8 *)names[i], 0);
    assert(h);
    vpi_put_value(h, &value, &time, modes[i]);
    assert(!vpi_chk_error(0));
  }
  return 0;
}

static void startup(void) {
  s_vpi_time time = {vpiSimTime, 0, 7, 0};
  s_cb_data callback = {cbAfterDelay, put, 0, &time, 0, 0, 0};
  assert(vpi_register_cb(&callback));
}
void (*vlog_startup_routines[])(void) = {startup, 0};
