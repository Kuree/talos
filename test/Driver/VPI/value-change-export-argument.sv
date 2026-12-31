// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -shared -fPIC -I%resource_dir/include %t/watch.c -o %t/watch.so
// RUN: talos -O0 --vpi=read %t/top.sv %t/watch.so -o %t/o0 && %t/o0 | FileCheck %s
// RUN: talos -O3 --vpi=read %t/top.sv %t/watch.so -o %t/read && %t/read | FileCheck %s
// RUN: talos -O3 --two-state --vpi=read %t/top.sv %t/watch.so -o %t/two && %t/two | FileCheck %s
// RUN: talos -O3 --vpi=full %t/top.sv %t/watch.so -o %t/full && %t/full | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode --vpi=read %t/top.sv %t/watch.so -o %t/bc && %t/bc | FileCheck %s

// Copy-in and assignment both change the static variable (13.4.2, 35.7,
// 38.36.1). A callback can call a second export in another scope (35.5.3).
// CHECK: arg 9
// CHECK-NEXT: add 3
// CHECK-NEXT: inner returned 4
// CHECK-NEXT: local 4
// CHECK-NEXT: arg 12
// CHECK-NEXT: stored 12
// CHECK-NEXT: result 12

//--- top.sv
module leaf;
  export "DPI-C" function inner;
  function int inner();
    static int z;
    z = 4;
    return z;
  endfunction
endmodule

module top;
  leaf sub();
  import "DPI-C" context function int fetch();
  export "DPI-C" function outer;
  function int outer(input int s);
    static int add;
    add = 3;
    s += add;
    return s;
  endfunction
  initial #7 $display("result %0d", fetch());
endmodule

//--- watch.c
#include <string.h>
#include <svdpi.h>
#include <vpi_user.h>

extern int outer(int);
extern int inner(void);
static vpiHandle arg;

static PLI_INT32 change(p_cb_data d) {
  vpi_printf("%s %d\n", d->user_data, d->value->value.integer);
  if (!strcmp(d->user_data, "add")) {
    svSetScope(svGetScopeFromName("top.sub"));
    vpi_printf("inner returned %d\n", inner());
  }
  return 0;
}

static vpiHandle watch(char *name, char *label) {
  s_vpi_time time = {.type = vpiSuppressTime};
  s_vpi_value value = {.format = vpiIntVal};
  s_cb_data cb = {.reason = cbValueChange, .cb_rtn = change,
                  .time = &time, .value = &value, .user_data = label,
                  .obj = vpi_handle_by_name(name, 0)};
  vpi_register_cb(&cb);
  return cb.obj;
}

static PLI_INT32 start(p_cb_data d) {
  arg = watch("top.outer.s", "arg");
  watch("top.outer.add", "add");
  watch("top.sub.inner.z", "local");
  return 0;
}

int fetch(void) {
  svScope scope = svGetScope();
  int result = outer(9);
  if (scope != svGetScope())
    vpi_printf("scope changed\n");
  s_vpi_value value = {.format = vpiIntVal};
  vpi_get_value(arg, &value);
  vpi_printf("stored %d\n", value.value.integer);
  return result;
}

static void setup(void) {
  s_cb_data cb = {.reason = cbStartOfSimulation, .cb_rtn = start};
  vpi_register_cb(&cb);
}
void (*vlog_startup_routines[])(void) = {setup, 0};
