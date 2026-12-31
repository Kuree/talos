// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -shared -fPIC -I%resource_dir/include %t/watch.c -o %t/watch.so
// RUN: talos -O0 --vpi=read %t/top.sv %t/watch.so -o %t/o0 && %t/o0 | FileCheck %s
// RUN: talos -O3 --vpi=read %t/top.sv %t/watch.so -o %t/read && %t/read | FileCheck %s
// RUN: talos -O3 --two-state --vpi=read %t/top.sv %t/watch.so -o %t/two && %t/two | FileCheck %s
// RUN: talos -O3 --vpi=full %t/top.sv %t/watch.so -o %t/full && %t/full | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic --vpi=read %t/top.sv %t/watch.so -o %t/gen && %t/gen | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode --vpi=read %t/top.sv %t/watch.so -o %t/bc && %t/bc | FileCheck %s

// A callback sees each change of a static argument of a function that an
// exported function calls (13.4.2, 35.7, 38.36.1). HDL calls `both`, `shared`
// and `other`, which keep no value in their arguments, so a callback on one of
// these is refused. Such calls do not refuse a callback on `answer`.
// CHECK: top.both.n: value change callbacks on an argument or return variable of this function or task are not supported
// CHECK-NEXT: top.shared.s: value change callbacks on an argument or return variable of this function or task are not supported
// CHECK-NEXT: top.other.k: value change callbacks on an argument or return variable of this function or task are not supported
// CHECK-NEXT: 2 top.answer 6
// CHECK-NEXT: 7 top.ex.n 9
// CHECK-NEXT: 7 top.plus.s 9
// CHECK-NEXT: 7 top.plus.s 11
// CHECK-NEXT: 7 top.answer 23
// CHECK-NEXT: result 23

//--- top.sv
module top;
  int answer;
  import "DPI-C" context function int fetch();
  export "DPI-C" function ex;
  export "DPI-C" function both;
  function int plus(input int s);
    s += 2;
    return s;
  endfunction
  function int ex(input int n);
    return plus(n);
  endfunction
  function int shared(input int s);
    s += 2;
    return s;
  endfunction
  function int both(input int n);
    return shared(n);
  endfunction
  function int other(input int k);
    return k + 1;
  endfunction
  initial begin
    #2 answer = other(both(3));
    #5 answer = fetch();
    #1 $display("result %0d", answer);
  end
endmodule

//--- watch.c
#include <vpi_user.h>

extern int ex(int);
extern int both(int);
int fetch(void) { return ex(9) + both(10); }

static PLI_INT32 change(p_cb_data d) {
  vpi_printf("%u %s %d\n", d->time->low, d->user_data,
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
    vpi_printf("%s: %s\n", name, error.message);
}

static PLI_INT32 start(p_cb_data d) {
  watch("top.ex.n");
  watch("top.plus.s");
  watch("top.both.n");
  watch("top.shared.s");
  watch("top.other.k");
  watch("top.answer");
  return 0;
}

static void setup(void) {
  s_cb_data cb = {.reason = cbStartOfSimulation, .cb_rtn = start};
  vpi_register_cb(&cb);
}
void (*vlog_startup_routines[])(void) = {setup, 0};
