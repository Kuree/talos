// REQUIRES: native-elf
// XFAIL: *
// IEEE 1800-2023 37.43 details 4–5 require the active frame and its exact activating parent, including frames without referenced automatics.
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos --vpi=full %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s

// CHECK: no arguments frame 1 current call 1
// CHECK-NEXT: function frame 1 current call 1 parent 1 activating call 1
// CHECK-NEXT: nested frame 1 current call 1 parent top.blk

//--- design.sv
module top;
  function automatic void f(input int x);
    $function_frame(x);
  endfunction

  initial begin : blk
    automatic int a = 2;
    $no_arguments;
    f(a);
    begin : inner
      automatic int z = 3;
      $nested_frame(z);
    end
  end
endmodule

//--- plugin.c
#include "sv_vpi_user.h"
#include <stdio.h>

static int currentCall(vpiHandle frame) {
  return frame &&
         vpi_compare_objects(vpi_handle(vpiStmt, frame),
                             vpi_handle(vpiSysTfCall, NULL));
}

static PLI_INT32 inspect(PLI_BYTE8 *data) {
  vpiHandle frame = vpi_handle(vpiFrame, NULL);
  vpiHandle parent = frame ? vpi_handle(vpiParent, frame) : NULL;
  if (*data == 'n') {
    printf("no arguments frame %d current call %d\n", !!frame,
           currentCall(frame));
  } else if (*data == 'f') {
    vpiHandle activating = parent ? vpi_handle(vpiStmt, parent) : NULL;
    printf("function frame %d current call %d parent %d activating call %d\n",
           !!frame, currentCall(frame), !!parent,
           activating && vpi_get(vpiType, activating) == vpiFuncCall);
  } else {
    vpiHandle origin = parent ? vpi_handle(vpiOrigin, parent) : NULL;
    const char *name = origin ? vpi_get_str(vpiFullName, origin) : NULL;
    printf("nested frame %d current call %d parent %s\n", !!frame,
           currentCall(frame), name ? name : "<missing>");
  }
  return 0;
}

static void startup(void) {
  const char *names[] = {"$no_arguments", "$function_frame", "$nested_frame"};
  const char *labels[] = {"none", "function", "inner"};
  for (unsigned i = 0; i < sizeof(names) / sizeof(*names); ++i) {
    s_vpi_systf_data task = {
        vpiSysTask, 0, (PLI_BYTE8 *)names[i], inspect, 0, 0,
        (PLI_BYTE8 *)labels[i]};
    vpi_register_systf(&task);
  }
}
void (*vlog_startup_routines[])(void) = {startup, 0};
