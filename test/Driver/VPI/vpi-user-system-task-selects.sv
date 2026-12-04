// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos --vpi=read -O3 %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s

// CHECK: array 2 queue 7 member 5 expression 3
// CHECK-NEXT: array 1 queue -8 member 6 expression 2

//--- design.sv
module top;
  typedef struct packed { logic [3:0] f; } packed_t;
  packed_t st = 5;
  logic [3:0] arr [2] = '{4'd1, 4'd2};
  int q[$] = '{7};
  int index = 1;
  initial begin
    $probe(arr[index], q[0], st.f, arr[index] + 1);
    index = 0;
    q[0] = -8;
    st.f = 6;
    $probe(arr[index], q[0], st.f, arr[index] + 1);
  end
endmodule

//--- plugin.c
#include "sv_vpi_user.h"
#include <stdio.h>

static PLI_INT32 probe(PLI_BYTE8 *data) {
  vpiHandle args = vpi_iterate(vpiArgument, vpi_handle(vpiSysTfCall, NULL));
  const PLI_INT32 kinds[] = {vpiVarSelect, vpiVarSelect, vpiReg, vpiOperation};
  const char *labels[] = {"array", "queue", "member", "expression"};
  for (unsigned i = 0; i < sizeof(kinds) / sizeof(*kinds); ++i) {
    vpiHandle arg = vpi_scan(args);
    if (vpi_get(vpiType, arg) != kinds[i]) {
      printf("wrong object type for %s\n", labels[i]);
      return 0;
    }
    s_vpi_value value = {vpiIntVal};
    vpi_get_value(arg, &value);
    if (vpi_chk_error(NULL)) {
      printf("cannot read %s\n", labels[i]);
      return 0;
    }
    printf("%s%s %d", i ? " " : "", labels[i], (int)value.value.integer);
  }
  printf("\n");
  return 0;
}

static void startup(void) {
  s_vpi_systf_data task = {vpiSysTask, 0, "$probe", probe, 0, 0, 0};
  vpi_register_systf(&task);
}
void (*vlog_startup_routines[])(void) = {startup, 0};
