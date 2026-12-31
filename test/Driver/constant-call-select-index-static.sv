// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -shared -fPIC -I%resource_dir/include %t/watch.c -o %t/watch.so
// RUN: talos -O0 --vpi=full %t/top.sv %t/watch.so -o %t/o0 && %t/o0 | FileCheck %s
// RUN: talos -O3 --vpi=read %t/top.sv %t/watch.so -o %t/read && %t/read | FileCheck %s
// RUN: talos -O3 --two-state --vpi=full %t/top.sv %t/watch.so -o %t/two && %t/two | FileCheck %s
// RUN: talos -O3 --vpi=full %t/top.sv %t/watch.so -o %t/full && %t/full | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode --vpi=full %t/top.sv %t/watch.so -o %t/bc && %t/bc | FileCheck %s

// A procedural select whose index is a constant-value call must still run the
// call when its static arguments or return variable are observable from HDL or
// VPI (IEEE 1800-2023 11.5.3, 13.4.1, 13.4.2, 37.41, 38.36.1).
// CHECK: cb top.idx.x 1 2
// CHECK-NEXT: cb top.idx.idx 1 2
// CHECK-NEXT: 23 2 2
// CHECK-NEXT: cb top.idx.x 2 1
// CHECK-NEXT: cb top.idx.idx 2 1
// CHECK-NEXT: 34 1 1
// CHECK-NEXT: cb top.f.u[1] 3 9
// CHECK-NEXT: arr 8 9
// CHECK-NEXT: cb top.f.u[1] 4 5
// CHECK-NEXT: arr 4 5 34

//--- top.sv
`timescale 1ns/1ns
module top;
  import "DPI-C" context function void look(input int r);
  typedef int pair[2];
  function int idx(input int x);
    return x;
  endfunction
  function int f(input pair u);
    return 1;
  endfunction
  int a[4], v;
  pair arg;
  initial begin
    a[1] = 17;
    a[2] = 23;
    #1 v = a[idx(2)];
    $display("%0d %0d %0d", v, idx.x, idx.idx);
    #1 a[idx(1)] = 34;
    $display("%0d %0d %0d", a[1], idx.x, idx.idx);
    arg = '{8, 9};
    #1 v = f(arg);
    look(0);
    #1 v = a[f('{4, 5})];
    look(v);
  end
endmodule

//--- watch.c
#include <vpi_user.h>

static PLI_INT32 change(p_cb_data d) {
  vpi_printf("cb %s %u %d\n", (char *)d->user_data, d->time->low,
             d->value->value.integer);
  return 0;
}

static void watch(char *name) {
  s_vpi_time time = {.type = vpiSimTime};
  s_vpi_value value = {.format = vpiIntVal};
  s_cb_data cb = {.reason = cbValueChange, .cb_rtn = change,
                  .time = &time, .value = &value, .user_data = name,
                  .obj = vpi_handle_by_name(name, 0)};
  vpi_register_cb(&cb);
}

static PLI_INT32 start(p_cb_data d) {
  watch("top.idx.x");
  watch("top.idx.idx");
  watch("top.f.u[1]");
  return 0;
}

void look(int r) {
  s_vpi_value v0 = {.format = vpiIntVal}, v1 = {.format = vpiIntVal};
  vpi_get_value(vpi_handle_by_name("top.f.u[0]", 0), &v0);
  vpi_get_value(vpi_handle_by_name("top.f.u[1]", 0), &v1);
  if (r)
    vpi_printf("arr %d %d %d\n", v0.value.integer, v1.value.integer, r);
  else
    vpi_printf("arr %d %d\n", v0.value.integer, v1.value.integer);
}

static void setup(void) {
  s_cb_data cb = {.reason = cbStartOfSimulation, .cb_rtn = start};
  vpi_register_cb(&cb);
}
void (*vlog_startup_routines[])(void) = {setup, 0};
