// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -shared -fPIC -I%resource_dir/include %t/watch.c -o %t/watch.so
// RUN: talos -O0 --vpi=read %t/top.sv %t/watch.so -o %t/o0 && %t/o0 | FileCheck %s
// RUN: talos -O3 --vpi=read %t/top.sv %t/watch.so -o %t/read && %t/read | FileCheck %s
// RUN: talos -O3 --two-state --vpi=read %t/top.sv %t/watch.so -o %t/two && %t/two | FileCheck %s
// RUN: talos -O3 --vpi=full %t/top.sv %t/watch.so -o %t/full && %t/full | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic --vpi=read %t/top.sv %t/watch.so -o %t/gen && %t/gen | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode --vpi=read %t/top.sv %t/watch.so -o %t/bc && %t/bc | FileCheck %s

// A callback on a static local sees each blocking store while the export
// is running. It can subscribe to the next store (35.7, 37.43, 38.36.1).
// CHECK: first 2 live 2 other 0
// CHECK-NEXT: other 7
// CHECK-NEXT: first 18 live 18 other 7
// CHECK-NEXT: returned 18 changes 3
// CHECK-NEXT: first 20 live 20 other 7
// CHECK-NEXT: other 14
// CHECK-NEXT: first 36 live 36 other 14
// CHECK-NEXT: nested 36 changes 6
// CHECK-NEXT: result 36

//--- top.sv
module leaf; endmodule
module top;
  leaf sub();
  import "DPI-C" context function int fetch();
  export "DPI-C" function update;
  function int update();
    static int first, other;
    first[3:0] += 2;
    other += 7;
    first[7:4] += 1;
    return first;
  endfunction
  initial #7 $display("result %0d", fetch());
endmodule

//--- watch.c
#include <svdpi.h>
#include <vpi_user.h>

extern int update(void);
static int changes;
static vpiHandle other, watch;

static vpiHandle observe(vpiHandle obj, PLI_INT32 (*routine)(p_cb_data)) {
  s_vpi_time time = {.type = vpiSimTime};
  s_vpi_value value = {.format = vpiIntVal};
  s_cb_data cb = {.reason = cbValueChange, .cb_rtn = routine,
                  .obj = obj, .time = &time, .value = &value};
  return obj ? vpi_register_cb(&cb) : 0;
}

static PLI_INT32 second(p_cb_data d) {
  ++changes;
  vpi_printf("other %d\n", d->value->value.integer);
  return 0;
}

static PLI_INT32 first(p_cb_data d) {
  s_vpi_value live = {.format = vpiIntVal}, next = {.format = vpiIntVal};
  vpi_get_value(d->obj, &live);
  vpi_get_value(other, &next);
  vpi_printf("first %d live %d other %d\n", d->value->value.integer,
             live.value.integer, next.value.integer);
  if (++changes == 1 && !observe(other, second))
    vpi_printf("second watch refused\n");
  return 0;
}

static PLI_INT32 start(p_cb_data d) {
  other = vpi_handle_by_name("top.update.other", 0);
  watch = observe(vpi_handle_by_name("top.update.first", 0), first);
  return 0;
}

// The second export runs inside a callback of the same context import.
static int result;
static PLI_INT32 nested(p_cb_data d) {
  svScope prior = svSetScope(svGetScopeFromName("top"));
  result = update();
  if (prior)
    svSetScope(prior);
  return 0;
}

int fetch(void) {
  int value = update();
  vpi_printf("returned %d changes %d\n", value, changes);
  s_cb_data cb = {.reason = cbInteractiveScopeChange, .cb_rtn = nested};
  vpiHandle trigger = vpi_register_cb(&cb);
  vpi_control(vpiSetInteractiveScope, vpi_handle_by_name("top.sub", 0));
  if (trigger)
    vpi_remove_cb(trigger);
  if (watch)
    vpi_remove_cb(watch);
  vpi_printf("nested %d changes %d\n", result, changes);
  return result;
}

static void setup(void) {
  s_cb_data cb = {.reason = cbStartOfSimulation, .cb_rtn = start};
  vpi_register_cb(&cb);
}
void (*vlog_startup_routines[])(void) = {setup, 0};
