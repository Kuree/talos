// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/app.c -I%resource_dir/include -o %t/app.so
// RUN: talos -O3 --vpi=full %t/tb.sv %t/app.so -o %t/sim
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t/sim > %t/out 2> %t/diag
// RUN: FileCheck %s < %t/out
// RUN: FileCheck %s --check-prefix=COUNTED < %t/diag

// A context import may call VPI from inside the generated code that calls it
// (IEEE 1800-2023 35.5.3, lrm-2023.txt:64303-64308), here before its
// application registers anything. The runtime counts the generated writers
// from the start.
// CHECK: probe count=01
// CHECK: probe count=04
// COUNTED: talos-range-sync {{.*}} counted=1

//--- tb.sv
module tb;
  timeunit 1ns;
  timeprecision 1ns;
  import "DPI-C" context function void probe();
  bit clk;
  logic [7:0] count = 0;
  always #5 clk = !clk;
  always @(posedge clk) begin
    count = count + 1;
    probe();
  end
  initial #40 $finish;
endmodule

//--- app.c
#include "vpi_user.h"

void probe(void) {
  s_vpi_value value = {.format = vpiHexStrVal};
  vpi_get_value(vpi_handle_by_name("tb.count", 0), &value);
  vpi_printf("probe count=%s\n", value.value.str);
}
