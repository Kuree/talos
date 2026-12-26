// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O0 --vpi=read %t/top.sv %t/plugin.so -o %t/read
// RUN: %t/read | FileCheck %s --match-full-lines
// RUN: talos -O0 --vpi=full %t/top.sv %t/plugin.so -o %t/full
// RUN: %t/full | FileCheck %s --match-full-lines

// A VPI client watches a variable, so that all assignments of the time step
// wait in the queue of the runtime. always @(wake) becomes ready only when the
// runtime prepares the NBA region. Its assignment is the last one and must not
// take place before those in the queue (IEEE 1800-2023 4.6(b), 10.4.2).

// CHECK: 0: 0000000000
// CHECK-NEXT: 10: 0000000000
// CHECK-NEXT: 20: 0000000000

//--- top.sv
module top;
  bit clk;
  task nop(); endtask
  bit wake;
  bit [62:0] watched;
  bit [39:0] last;
  always #5 clk = ~clk;
  always @(posedge clk) begin
  end
  always @(posedge clk) begin
    last <= ~last;
    wake = ~wake;
    watched[34:27] <= watched[34:27];
    nop();
  end
  always @(wake) last <= 0;
  initial begin
    repeat (3) begin
      $display("%0t: %h", $time, last);
      #10;
    end
    $finish(0);
  end
endmodule

//--- plugin.c
#include "vpi_user.h"

static PLI_INT32 changed(p_cb_data data) { return 0; }

static PLI_INT32 start(p_cb_data unused) {
  static s_vpi_time time = {vpiSuppressTime};
  static s_vpi_value value = {vpiSuppressVal};
  s_cb_data data = {cbValueChange, changed,
                    vpi_handle_by_name((PLI_BYTE8 *)"top.watched", 0), &time,
                    &value};
  vpi_register_cb(&data);
  return 0;
}

static void startup(void) {
  s_cb_data data = {cbStartOfSimulation, start};
  vpi_register_cb(&data);
}

void (*vlog_startup_routines[])(void) = {startup, 0};
