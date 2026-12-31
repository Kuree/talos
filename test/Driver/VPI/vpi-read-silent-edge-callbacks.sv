// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O3 --vpi=read %t/design.sv %t/plugin.so -o %t/read
// RUN: %t/read | FileCheck %s
// RUN: talos -O3 --vpi=full %t/design.sv %t/plugin.so -o %t/full
// RUN: %t/full | FileCheck %s

// A client asks for one callback in each falling edge of a clock, at which the
// design itself has nothing to do. Each comes in its own time slot, or after
// its delay (IEEE 1800-2023 4.4.3, 38.36.2).
// CHECK: cbReadOnlySynch asked at 10 came at 10 clk=0
// CHECK-NEXT: cbReadWriteSynch asked at 20 came at 20 clk=0
// CHECK-NEXT: cbNBASynch asked at 30 came at 30 clk=0
// CHECK-NEXT: cbAtEndOfSimTime asked at 40 came at 40 clk=0
// CHECK-NEXT: cbAfterDelay 0 asked at 50 came at 50 clk=0
// CHECK-NEXT: cbAfterDelay 1 asked at 60 came at 61 clk=0
// CHECK-NOT: came

//--- design.sv
module top;
  logic clk = 0;
  logic [7:0] a = 0;
  wire [7:0] #1 late = a;
  always #5 clk = ~clk;
  always @(posedge clk) a <= a + 1;
  initial #72 $finish(0);
endmodule

//--- plugin.c
#include <sv_vpi_user.h>

static const struct {
  const char *name;
  PLI_INT32 reason;
  unsigned delay;
} asks[] = {{"cbReadOnlySynch", cbReadOnlySynch, 0},
            {"cbReadWriteSynch", cbReadWriteSynch, 0},
            {"cbNBASynch", cbNBASynch, 0},
            {"cbAtEndOfSimTime", cbAtEndOfSimTime, 0},
            {"cbAfterDelay 0", cbAfterDelay, 0},
            {"cbAfterDelay 1", cbAfterDelay, 1}};
static unsigned next, asked;

static PLI_INT32 came(p_cb_data data) {
  s_vpi_value value = {.format = vpiIntVal};
  vpi_get_value(vpi_handle_by_name((PLI_BYTE8 *)"top.clk", 0), &value);
  vpi_printf("%s asked at %u came at %u clk=%d\n", data->user_data, asked,
             data->time->low, value.value.integer);
  return 0;
}

static PLI_INT32 changed(p_cb_data data) {
  if (data->value->value.integer || data->time->low == 0 ||
      next == sizeof(asks) / sizeof(*asks))
    return 0;
  asked = data->time->low;
  s_vpi_time time = {.type = vpiSimTime, .low = asks[next].delay};
  s_cb_data callback = {.reason = asks[next].reason,
                        .cb_rtn = came,
                        .time = &time,
                        .user_data = (PLI_BYTE8 *)asks[next].name};
  ++next;
  if (!vpi_register_cb(&callback))
    vpi_printf("no callback\n");
  return 0;
}

static PLI_INT32 start(p_cb_data data) {
  (void)data;
  static s_vpi_time time = {.type = vpiSimTime};
  static s_vpi_value value = {.format = vpiIntVal};
  s_cb_data callback = {.reason = cbValueChange,
                        .cb_rtn = changed,
                        .obj = vpi_handle_by_name((PLI_BYTE8 *)"top.clk", 0),
                        .time = &time,
                        .value = &value};
  vpi_register_cb(&callback);
  return 0;
}

static void setup(void) {
  s_cb_data callback = {.reason = cbStartOfSimulation, .cb_rtn = start};
  vpi_register_cb(&callback);
}

void (*vlog_startup_routines[])(void) = {setup, 0};
