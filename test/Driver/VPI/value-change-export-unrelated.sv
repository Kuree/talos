// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -shared -fPIC -I%resource_dir/include %t/watch.c -o %t/watch.so
// RUN: talos -O0 --vpi=full %t/top.sv %t/watch.so -o %t/o0 && %t/o0 | FileCheck %s
// RUN: talos -O3 --vpi=read %t/top.sv %t/watch.so -o %t/read && %t/read | FileCheck %s
// RUN: talos -O3 --two-state --vpi=full %t/top.sv %t/watch.so -o %t/two && %t/two | FileCheck %s
// RUN: talos -O3 --vpi=full %t/top.sv %t/watch.so -o %t/full && %t/full | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode --vpi=full %t/top.sv %t/watch.so -o %t/bc && %t/bc | FileCheck %s

// An uncalled export or a reachable export with bounded writes only refuses
// value-change callbacks on the variables that an export can write without
// publishing them. Unrelated watches continue to receive changes (35.7,
// 38.36.1).
// CHECK: refused top.g: value change callbacks on a variable written by an exported function are not supported
// CHECK-NEXT: refused top.called.x: value change callbacks on a variable written by an exported function are not supported
// CHECK-NEXT: cb top.a 1 5
// CHECK-NEXT: cb top.t.localval 1 5
// CHECK-NEXT: read top.g 12
// CHECK-NEXT: read top.called.x 8
// CHECK-NEXT: cb top.r 2 8
// CHECK-NEXT: cb top.flag 2 1
// CHECK-NEXT: cb top.a 3 7
// CHECK-NEXT: cb top.t.localval 3 7
// CHECK-NEXT: done 7 7 8 1 12 0

//--- top.sv
`timescale 1ns/1ns
module top;
  import "DPI-C" context function int fetch();
  export "DPI-C" function uncalled;
  export "DPI-C" function called;
  int a, g, r, flag, seen;
  function int uncalled();
    return 9;
  endfunction
  function int called(input int x);
    g = x + 7;
    x += 3;
    return x;
  endfunction
  task t(input int v);
    int localval;
    localval = v;
  endtask
  always @(uncalled.uncalled) seen++;
  initial begin
    wait (called.x == 8);
    flag = 1;
  end
  initial begin
    #1 a = 5; t(a);
    #1 r = fetch();
    #1 a = 7; t(a);
    #1 $display("done %0d %0d %0d %0d %0d %0d", a, t.localval, r, flag, g, seen);
  end
endmodule

//--- watch.c
#include <vpi_user.h>

extern int called(int);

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
  s_vpi_error_info error = {0};
  if (!vpi_register_cb(&cb) && vpi_chk_error(&error))
    vpi_printf("refused %s: %s\n", name, error.message);
}

static void read_int(char *name) {
  s_vpi_value value = {.format = vpiIntVal};
  vpi_get_value(vpi_handle_by_name(name, 0), &value);
  vpi_printf("read %s %d\n", name, value.value.integer);
}

static PLI_INT32 start(p_cb_data d) {
  watch("top.g");
  watch("top.called.x");
  watch("top.a");
  watch("top.t.localval");
  watch("top.flag");
  watch("top.r");
  return 0;
}

int fetch(void) {
  int r = called(5);
  read_int("top.g");
  read_int("top.called.x");
  return r;
}

static void setup(void) {
  s_cb_data cb = {.reason = cbStartOfSimulation, .cb_rtn = start};
  vpi_register_cb(&cb);
}
void (*vlog_startup_routines[])(void) = {setup, 0};
