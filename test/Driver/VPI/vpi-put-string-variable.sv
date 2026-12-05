// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: timeout 600 %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: timeout 600 talos --vpi=full -O1 %t/design.sv %t/plugin.so -o %t/sim
// RUN: timeout 300 %t/sim | FileCheck %s

// CHECK: vpi immediate=new string
// CHECK-NEXT: HDL 1 text=new string
// CHECK-NEXT: vpi before delay=new string
// CHECK-NEXT: HDL 4 text=delayed string
// CHECK-NEXT: vpi after delay=delayed string
// CHECK-NEXT: HDL final=delayed string

//--- design.sv
module top;
  string text = "initial";
  initial forever @(text) $display("HDL %0t text=%s", $time, text);
  initial #6 begin
    $display("HDL final=%s", text);
    $finish;
  end
endmodule

//--- plugin.c
#include <vpi_user.h>

static void read_text(vpiHandle text, const char *when) {
  s_vpi_value value = {.format = vpiStringVal};
  vpi_get_value(text, &value);
  vpi_printf("vpi %s=%s\n", when, value.value.str);
}

static void put_text(vpiHandle text, p_vpi_value value, p_vpi_time time,
                     PLI_INT32 mode) {
  vpi_put_value(text, value, time, mode);
  s_vpi_error_info error = {0};
  if (vpi_chk_error(&error))
    vpi_printf("put: %s\n", error.message);
}

static PLI_INT32 put(p_cb_data cb) {
  vpiHandle text = vpi_handle_by_name("top.text", 0);
  char pending[] = "delayed string";
  s_vpi_value value = {.format = vpiStringVal, .value.str = "new string"};
  put_text(text, &value, 0, vpiNoDelay);
  read_text(text, "immediate");
  s_vpi_time delay = {.type = vpiSimTime, .low = 3};
  value.value.str = pending;
  put_text(text, &value, &delay, vpiTransportDelay);
  pending[0] = 'X';
  vpi_free_object(text);
  return 0;
}

static PLI_INT32 check(p_cb_data cb) {
  vpiHandle text = vpi_handle_by_name("top.text", 0);
  if (cb->time->low == 2) {
    // Assigning equal contents must not wake the HDL waiter again.
    s_vpi_value value = {.format = vpiStringVal, .value.str = "new string"};
    put_text(text, &value, 0, vpiNoDelay);
    read_text(text, "before delay");
  } else {
    read_text(text, "after delay");
  }
  vpi_free_object(text);
  return 0;
}

static void after(unsigned ticks, PLI_INT32 (*fn)(p_cb_data)) {
  s_vpi_time delay = {.type = vpiSimTime, .low = ticks};
  s_cb_data cb = {.reason = cbAfterDelay, .cb_rtn = fn, .time = &delay};
  vpi_register_cb(&cb);
}

static void setup(void) {
  after(1, put);
  after(2, check);
  after(5, check);
}

void (*vlog_startup_routines[])(void) = {setup, 0};
