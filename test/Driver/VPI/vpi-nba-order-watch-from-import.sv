// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O3 --vpi=read %t/top.sv %t/plugin.so -o %t/read
// RUN: %t/read | FileCheck %s --match-full-lines
// RUN: talos -O0 --vpi=full %t/top.sv %t/plugin.so -o %t/full
// RUN: %t/full | FileCheck %s --match-full-lines
// RUN: talos -O0 --vpi=full --execution-tier=bytecode %t/top.sv %t/plugin.so -o %t/bytecode
// RUN: %t/bytecode | FileCheck %s --match-full-lines

// A context import begins to watch variables which the same time step has
// assigned before, one in generated code and the other one in a process that the
// runtime runs. No application has registered anything until then (IEEE
// 1800-2023 35.5.3). The updates take place in the order of the assignments
// (4.6(b), 10.4.2).

// CHECK: first=1 second=0
// CHECK-NEXT: first=1 second=1
// CHECK-NEXT: 2: first=1 second=1
// CHECK-NEXT: third=1 fourth=0
// CHECK-NEXT: third=1 fourth=1
// CHECK-NEXT: 4: third=1 fourth=1

//--- top.sv
module top;
  import "DPI-C" context function void watch_both(input int pair);
  bit clk, wake, go, wake2, go2;
  bit first, second, third, fourth;
  always #50 clk = ~clk;
  assert property (@(posedge clk) 1);
  always @(posedge wake) begin
    first <= 1;
    go = 1;
  end
  initial begin
    wait (go);
    second <= 1;
    watch_both(1);
  end
  always @(posedge wake2) begin
    fourth <= 1;
    go2 = 1;
  end
  initial begin
    wait (go2);
    watch_both(2);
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

void watch_both(int pair) {
  if (pair == 1) {
    watch("top.first", "1");
    watch("top.second", "1");
  } else {
    watch("top.third", "2");
    watch("top.fourth", "2");
  }
}

static void startup(void) {}

void (*vlog_startup_routines[])(void) = {startup, 0};
