// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/app.c -I%resource_dir/include -o %t/app.so
// RUN: talos -O3 --vpi=full %t/tb.sv %t/app.so -o %t/sim
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t/sim 2>&1 | FileCheck %s --check-prefix=DORMANT --implicit-check-not=talos-range-sync
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t/sim +register 2>&1 | FileCheck %s --check-prefix=REGISTER

// A context import may call VPI from inside the generated code that calls it
// (IEEE 1800-2023 35.5.3, lrm-2023.txt:64303-64308). One that only reads
// registers nothing that can run later, so the generated writers go
// uncounted. One that separates the planes with a put and registers a
// cbReadWriteSynch callback (38.36.2, lrm-2023.txt:74358-74359) does so
// beneath the process that called it, which stores count again after the
// import returns: its next call, and the callback, read the new count.
// DORMANT: probe count=01
// DORMANT: probe count=11
// DORMANT: probe count=12
// DORMANT: probe count=22
// REGISTER: probe count=01
// REGISTER: probe count=11
// REGISTER: synch count=11
// REGISTER: probe count=12
// REGISTER: probe count=22
// REGISTER: talos-range-sync ranged=

//--- tb.sv
module tb;
  timeunit 1ns;
  timeprecision 1ns;
  import "DPI-C" context function void probe();
  bit clk;
  logic [7:0] count = 0;
  logic [7:0] other = 0;
  always #5 clk = !clk;
  always @(posedge clk) begin
    count = count + 1;
    probe();
    count = count + 8'h10;
    probe();
  end
  initial #20 $finish;
endmodule

//--- app.c
#include "vpi_user.h"
#include <string.h>

static int registering = -1;

static void show(const char *where) {
  s_vpi_value value = {.format = vpiHexStrVal};
  vpi_get_value(vpi_handle_by_name("tb.count", 0), &value);
  vpi_printf("%s count=%s\n", where, value.value.str);
}

static PLI_INT32 synch(p_cb_data data) {
  show("synch");
  return 0;
}

void probe(void) {
  if (registering < 0) {
    s_vpi_vlog_info info;
    registering = 0;
    if (vpi_get_vlog_info(&info))
      for (int i = 0; i < info.argc; ++i)
        registering |= !strcmp(info.argv[i], "+register");
    if (registering) {
      s_vpi_value one = {.format = vpiIntVal, .value.integer = 1};
      vpi_put_value(vpi_handle_by_name("tb.other", 0), &one, 0, vpiNoDelay);
      s_vpi_time now = {.type = vpiSimTime};
      s_cb_data callback = {.reason = cbReadWriteSynch, .cb_rtn = synch,
                            .time = &now};
      vpi_register_cb(&callback);
    }
  }
  show("probe");
}
