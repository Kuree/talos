// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O3 --vpi=read %t/top.sv %t/plugin.so -o %t/read
// RUN: %t/read | FileCheck %s --match-full-lines
// RUN: talos -O0 --vpi=full %t/top.sv %t/plugin.so -o %t/full
// RUN: %t/full | FileCheck %s --match-full-lines
// RUN: talos -O0 --vpi=full --execution-tier=bytecode %t/top.sv %t/plugin.so -o %t/bytecode
// RUN: %t/bytecode | FileCheck %s --match-full-lines

// A VPI client begins to watch variables after they have been assigned in the
// same time step: one assignment in generated code, the other one in a process
// that the runtime runs. Their updates take place in the order of the
// assignments (IEEE 1800-2023 4.6(b), 10.4.2), so the callback of the later one
// sees both and that of the earlier one sees only its own.

// CHECK: first=1 second=0
// CHECK-NEXT: first=1 second=1
// CHECK-NEXT: 2: first=1 second=1
// CHECK-NEXT: third=1 fourth=0
// CHECK-NEXT: third=1 fourth=1
// CHECK-NEXT: 4: third=1 fourth=1

//--- top.sv
module top;
  bit clk, show, wake, go, wake2, done, last;
  bit first, second, third, fourth;
  always #50 clk = ~clk;
  assert property (@(posedge clk) 1);
  // Generated code, and then the runtime. The last assignment is made while
  // the client watches its variable.
  always @(posedge wake) begin
    first <= 1;
    go = 1;
  end
  initial begin
    wait (go);
    second <= 1;
    show = 1;
    show <= 1;
  end
  // The runtime, and then generated code.
  always @(posedge wake2) begin
    fourth <= 1;
    show = 0;
  end
  initial begin
    #1 wake = 1;
    #1 $display("%0t: first=%b second=%b", $time, first, second);
    #1 third <= 1;
    wake2 = 1;
    #1 $display("%0t: third=%b fourth=%b", $time, third, fourth);
    $finish(0);
  end
endmodule

//--- plugin.c
#include "vpi_user.h"

static s_vpi_time time = {vpiSuppressTime};
static s_vpi_value none = {vpiSuppressVal};

static int get(char *name) {
  s_vpi_value value = {vpiIntVal};
  vpi_get_value(vpi_handle_by_name(name, 0), &value);
  return (int)value.value.integer;
}

static PLI_INT32 changed(p_cb_data data) {
  if (data->user_data[0] == '1')
    vpi_printf("first=%d second=%d\n", get("top.first"), get("top.second"));
  else
    vpi_printf("third=%d fourth=%d\n", get("top.third"), get("top.fourth"));
  return 0;
}

static void watch(char *name, char *pair) {
  s_cb_data data = {cbValueChange, changed, vpi_handle_by_name(name, 0), &time,
                    &none, 0, pair};
  vpi_register_cb(&data);
}

static PLI_INT32 show(p_cb_data data) {
  if (get("top.show")) {
    watch("top.first", "1");
    watch("top.second", "1");
  } else {
    watch("top.third", "2");
    watch("top.fourth", "2");
  }
  return 0;
}

static PLI_INT32 start(p_cb_data unused) {
  s_cb_data data = {cbValueChange, show, vpi_handle_by_name("top.show", 0),
                    &time, &none};
  vpi_register_cb(&data);
  return 0;
}

static void startup(void) {
  s_cb_data data = {cbStartOfSimulation, start};
  vpi_register_cb(&data);
}

void (*vlog_startup_routines[])(void) = {startup, 0};
