// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/app.c -I%resource_dir/include -o %t/app.so
// RUN: talos -O3 --vpi=full %t/tb.sv %t/app.so -o %t/sim
// RUN: not %t/sim 2>&1 | FileCheck %s --implicit-check-not=never

// A startup routine may register callbacks only for the reasons of 36.10.2
// (lrm-2023.txt:65189-65202). A value-change registration there ends the run
// with its status before elaboration's callbacks, without a VPI state.
// CHECK: simulation ended: invalid design metadata (status 16)

//--- tb.sv
module tb;
  initial $display("never");
endmodule

//--- app.c
#include "vpi_user.h"

static PLI_INT32 nothing(p_cb_data data) { return 0; }

static void install(void) {
  s_cb_data data = {.reason = cbValueChange, .cb_rtn = nothing};
  vpi_register_cb(&data);
}

void (*vlog_startup_routines[])(void) = {install, 0};
