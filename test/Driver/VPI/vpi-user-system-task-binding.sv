// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos --vpi=read %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim +resolve | FileCheck %s --check-prefix=RESOLVE
// RUN: not %t/sim 2>&1 | FileCheck %s --check-prefix=MISSING
// RUN: not %t/sim +missing 2>&1 | FileCheck %s --check-prefix=MISSING-BOTH
// RUN: not %t/sim +function 2>&1 | FileCheck %s --check-prefix=FUNCTION
// RUN: not %t/sim +twice 2>&1 | FileCheck %s --check-prefix=TWICE

// IEEE 1800-2023 36.9.1: user-defined system tasks are registered by startup
// routines. A name the source calls that no startup routine registered raises
// cbUnresolvedSystf, whose user_data points to the name (38.36.3); the
// callback may register it. The startup library chooses its registrations from
// the first command-line argument (vpi_get_vlog_info). Reading arguments needs
// only --vpi=read.
// RESOLVE: cbUnresolvedSystf $late
// RESOLVE-NEXT: registered late $late(4)
// RESOLVE-NEXT: registered late $late(5)
// RESOLVE-NEXT: registered at startup $other

// A name that stays unregistered fails before simulation starts, as does a
// system function registration of a name called as a task (user-defined system
// functions are not supported yet) and a name registered twice.
// MISSING: cbUnresolvedSystf $late
// MISSING-NEXT: error: user-defined system task $late has no VPI registration
// MISSING-NOT: registered
// MISSING-BOTH: cbUnresolvedSystf $late
// MISSING-BOTH-NEXT: cbUnresolvedSystf $other
// MISSING-BOTH-NEXT: error: user-defined system task $late has no VPI registration
// MISSING-BOTH-NEXT: user-defined system task $other has no VPI registration
// FUNCTION-NOT: cbUnresolvedSystf
// FUNCTION: error: user-defined system task $late is registered as a system function; calling one as a task is not supported
// TWICE: cbUnresolvedSystf $late
// TWICE-NEXT: error: user-defined system task $late has no VPI registration
// TWICE-NEXT: user-defined system task $other has more than one VPI registration

//--- design.sv
module top;
  int value = 4;
  initial begin
    $late(value);
    $late(value + 1);
    $other;
  end
endmodule

//--- plugin.c
#include "sv_vpi_user.h"
#include <stdio.h>
#include <string.h>

static const char *mode = "";

static PLI_INT32 late(PLI_BYTE8 *data) {
  vpiHandle call = vpi_handle(vpiSysTfCall, NULL);
  vpiHandle args = vpi_iterate(vpiArgument, call);
  s_vpi_value value = {vpiIntVal};
  vpi_get_value(vpi_scan(args), &value);
  vpi_release_handle(args);
  printf("%s %s(%d)\n", data, vpi_get_str(vpiName, call),
         (int)value.value.integer);
  fflush(stdout);
  return 0;
}

static PLI_INT32 other(PLI_BYTE8 *data) {
  printf("%s $other\n", data);
  fflush(stdout);
  return 0;
}

static PLI_INT32 unresolved(p_cb_data data) {
  printf("cbUnresolvedSystf %s\n", data->user_data);
  fflush(stdout);
  if (!strcmp(mode, "+resolve")) {
    s_vpi_systf_data task = {vpiSysTask, 0, data->user_data, late, 0, 0,
                             "registered late"};
    vpi_register_systf(&task);
  }
  return 0;
}

static void startup(void) {
  s_vpi_vlog_info info;
  if (vpi_get_vlog_info(&info) && info.argc > 1)
    mode = info.argv[1];
  s_vpi_systf_data task = {vpiSysTask, 0, "$other", other, 0, 0,
                           "registered at startup"};
  if (strcmp(mode, "+missing"))
    vpi_register_systf(&task);
  if (!strcmp(mode, "+twice"))
    vpi_register_systf(&task);
  if (!strcmp(mode, "+function")) {
    s_vpi_systf_data function = {vpiSysFunc, vpiIntFunc, "$late", late, 0, 0, 0};
    vpi_register_systf(&function);
  }
  s_cb_data callback = {cbUnresolvedSystf, unresolved};
  vpi_register_cb(&callback);
}
void (*vlog_startup_routines[])(void) = {startup, 0};
