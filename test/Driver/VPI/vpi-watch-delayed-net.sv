// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O3 --vpi=read %t/design.sv %t/plugin.so -o %t/read
// RUN: %t/read | FileCheck %s
// RUN: talos -O3 --vpi=full %t/design.sv %t/plugin.so -o %t/full
// RUN: %t/full | FileCheck %s

// A client watches nets with a delay, or with a driver that has one, from the
// start of the simulation. Such a net is unknown until its first update, a bit
// without a driver stays z (IEEE 1800-2023 6.7.1, 10.3.3, 28.16), and each
// change calls the client at its time (38.36.1).
// CHECK-DAG: 0 top.net xxxx
// CHECK-DAG: 0 top.gate x
// CHECK-DAG: 0 top.part zx
// CHECK: 1 top.part z1
// CHECK-NEXT: 2 top.gate 0
// CHECK-NEXT: 3 top.net 0001
// CHECK-NEXT: 6 top.part z0
// CHECK-NEXT: 8 top.net 0010
// CHECK-NEXT: 16 top.part z1
// CHECK-NEXT: 17 top.gate 1
// CHECK-NEXT: 18 top.net 0011
// CHECK-NOT: top.

//--- design.sv
module top;
  logic clk = 0;
  logic [3:0] a = 1;
  wire [3:0] #3 net = a;
  wire gate;
  and #2 (gate, a[0], a[1]);
  wire [1:0] part;
  assign #1 part[0] = a[0];
  always #5 clk = ~clk;
  always @(posedge clk) a <= a + 1;
  initial #19 $finish(0);
endmodule

//--- plugin.c
#include <vpi_user.h>

static PLI_INT32 changed(p_cb_data data) {
  vpi_printf("%u %s %s\n", data->time->low, data->user_data,
             data->value->value.str);
  return 0;
}

static PLI_INT32 start(p_cb_data data) {
  (void)data;
  static const char *names[] = {"top.net", "top.gate", "top.part"};
  static s_vpi_time time = {.type = vpiSimTime};
  static s_vpi_value value = {.format = vpiBinStrVal};
  for (unsigned i = 0; i != 3; ++i) {
    s_cb_data callback = {.reason = cbValueChange,
                          .cb_rtn = changed,
                          .obj = vpi_handle_by_name((PLI_BYTE8 *)names[i], 0),
                          .time = &time,
                          .value = &value,
                          .user_data = (PLI_BYTE8 *)names[i]};
    if (!vpi_register_cb(&callback))
      vpi_printf("no callback for %s\n", names[i]);
  }
  return 0;
}

static void setup(void) {
  s_cb_data callback = {.reason = cbStartOfSimulation, .cb_rtn = start};
  vpi_register_cb(&callback);
}

void (*vlog_startup_routines[])(void) = {setup, 0};
