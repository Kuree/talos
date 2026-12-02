// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O1 --vpi=full %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s

// IEEE 1800-2023 38.34: a zero-delay vpiInertialDelay put lands in the NBA
// region of the time slot (4.4.2.4). cbNBASynch runs right before that region
// (38.36.2: it "shall occur immediately before the nonblocking assignment
// events are processed") and cbReadWriteSynch right after it, in Post-NBA
// (4.4.3.4). A callback of either kind that puts and then registers itself
// again for the same time slot until it reads the new value must not starve
// the put: the put was scheduled before the second registration, so it lands
// first, and the second pass reads it. The plugin stops after four passes, so a
// starved put shows as more passes instead of a hang. Puts and callbacks
// due in one slot take turns in the order they were scheduled and
// registered: of two cbNBASynch callbacks registered before and after a
// put, the first reads the old value and the second the new one (t=3).
// CHECK: top.x pass=1 t=1 value=0
// CHECK-NEXT: top.x pass=2 t=1 value=1
// CHECK-NEXT: top.y pass=1 t=2 value=0
// CHECK-NEXT: top.y pass=2 t=2 value=1
// CHECK-NEXT: top.z before t=3 value=0
// CHECK-NEXT: top.z after t=3 value=1
// CHECK-NEXT: final x=1 y=1 z=1

//--- design.sv
module top;
  logic [7:0] x = 0, y = 0, z = 0;
  initial #5 $finish;
  final $display("final x=%0d y=%0d z=%0d", x, y, z);
endmodule

//--- plugin.c
#include "vpi_user.h"
#include <assert.h>
#include <stdio.h>

struct probe {
  PLI_BYTE8 *name;
  PLI_INT32 reason;
  int passes;
};
static struct probe rw = {"top.x", cbReadWriteSynch, 0};
static struct probe nba = {"top.y", cbNBASynch, 0};

static PLI_INT32 sync(p_cb_data data);

static void arm(struct probe *probe) {
  s_vpi_time now = {vpiSimTime, 0, 0, 0};
  s_cb_data callback = {probe->reason, sync, 0, &now, 0, 0, (PLI_BYTE8 *)probe};
  assert(vpi_register_cb(&callback));
}

static PLI_INT32 sync(p_cb_data data) {
  struct probe *probe = (struct probe *)data->user_data;
  vpiHandle object = vpi_handle_by_name(probe->name, 0);
  s_vpi_value value = {vpiIntVal, {0}};
  vpi_get_value(object, &value);
  printf("%s pass=%d t=%u value=%d\n", probe->name, ++probe->passes,
         data->time->low, value.value.integer);
  if (probe->passes == 1) {
    s_vpi_value one = {vpiIntVal, {0}};
    one.value.integer = 1;
    s_vpi_time now = {vpiSimTime, 0, 0, 0};
    vpi_put_value(object, &one, &now, vpiInertialDelay);
    assert(!vpi_chk_error(0));
  }
  if (value.value.integer != 1 && probe->passes < 4)
    arm(probe);
  return 0;
}

static PLI_INT32 order(p_cb_data data) {
  vpiHandle z = vpi_handle_by_name("top.z", 0);
  s_vpi_value value = {vpiIntVal, {0}};
  vpi_get_value(z, &value);
  printf("top.z %s t=%u value=%d\n", data->user_data, data->time->low,
         value.value.integer);
  return 0;
}

static void watch(PLI_BYTE8 *label) {
  s_vpi_time now = {vpiSimTime, 0, 0, 0};
  s_cb_data callback = {cbNBASynch, order, 0, &now, 0, 0, label};
  assert(vpi_register_cb(&callback));
}

static PLI_INT32 ordered(p_cb_data data) {
  watch("before");
  s_vpi_value one = {vpiIntVal, {0}};
  one.value.integer = 1;
  s_vpi_time now = {vpiSimTime, 0, 0, 0};
  vpi_put_value(vpi_handle_by_name("top.z", 0), &one, &now, vpiInertialDelay);
  assert(!vpi_chk_error(0));
  watch("after");
  return 0;
}

static PLI_INT32 start(p_cb_data data) {
  arm((struct probe *)data->user_data);
  return 0;
}

static void at(PLI_UINT32 delay, struct probe *probe) {
  s_vpi_time time = {vpiSimTime, 0, delay, 0};
  s_cb_data callback = {cbAfterDelay, start, 0, &time, 0, 0, (PLI_BYTE8 *)probe};
  assert(vpi_register_cb(&callback));
}

static void startup(void) {
  at(1, &rw);
  at(2, &nba);
  s_vpi_time time = {vpiSimTime, 0, 3, 0};
  s_cb_data callback = {cbAfterDelay, ordered, 0, &time, 0, 0, 0};
  assert(vpi_register_cb(&callback));
}
void (*vlog_startup_routines[])(void) = {startup, 0};
