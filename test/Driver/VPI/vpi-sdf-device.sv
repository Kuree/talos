// RUN: %split-file %s %t
// RUN: cd %t && %target_clang %target_pic -c gate.c -I%resource_dir/include -o gate.o
// RUN: cd %t && talos -O3 --vpi=read design.sv gate.o -o sim && ./sim | FileCheck %s
// RUN: cd %t && talos -O3 --vpi=full --execution-tier=bytecode design.sv gate.o -o sim && ./sim | FileCheck %s

// RUN: cd %t && talos -O3 --vpi=full -DWRITE design.sv gate.o -o sim && ./sim | FileCheck %s --check-prefix=WRITE

// DEVICE increments the primitive's own delays (32.4.1, 38.10).
// CHECK: active 6 7
// CHECK-NEXT: corners 4 6 8 5 7 9
// CHECK-NEXT: 26 1
// CHECK-NEXT: 47 0

// A VPI append sees the first increment. The next increment sees the append.
// WRITE: active 7 8
// WRITE-NEXT: corners 4 7 8 5 8 9
// WRITE-NEXT: active 11 13
// WRITE-NEXT: corners 7 11 13 9 13 15
// WRITE-NEXT: 31 1
// WRITE-NEXT: 53 0

//--- design.sv
`timescale 1ns/1ns
module dut(input wire a, output wire y);
  buf #(1:2:3) b(y, a);
endmodule
module top;
  bit a;
  wire y;
  dut u(a, y);
  import "DPI-C" context function void read_gate();
`ifdef WRITE
  import "DPI-C" context function void append_gate();
`endif
  initial begin
    #4 $sdf_annotate("device.sdf");
    #6 read_gate();
`ifdef WRITE
    append_gate();
    read_gate();
    $sdf_annotate("device.sdf");
    read_gate();
`endif
    #10 a = 1;
    #20 a = 0;
  end
  always @(y) if ($time >= 20) $display("%0d %b", $time, y);
endmodule

//--- device.sdf
(DELAYFILE (SDFVERSION "4.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "dut") (INSTANCE u)
    (DELAY (INCREMENT (DEVICE y (3:4:5) (4:5:6))))))

//--- gate.c
#include "sv_vpi_user.h"
#include <stdio.h>
void read_gate(void) {
  vpiHandle gate = vpi_handle_by_name("top.u.b", 0);
  for (int mtm = 0; mtm <= 1; ++mtm) {
    s_vpi_time times[6] = {0};
    s_vpi_delay delays = {.da = times, .no_of_delays = 2,
                          .time_type = vpiSimTime, .mtm_flag = mtm};
    vpi_get_delays(gate, &delays);
    printf("%s", mtm ? "corners" : "active");
    for (int i = 0; i < (mtm ? 6 : 2); ++i)
      printf(" %u", times[i].low);
    puts("");
  }
  vpi_release_handle(gate);
}

void append_gate(void) {
  vpiHandle gate = vpi_handle_by_name("top.u.b", 0);
  s_vpi_time times[2] = {{.low = 1}, {.low = 1}};
  s_vpi_delay delays = {.da = times, .no_of_delays = 2,
                        .time_type = vpiSimTime, .append_flag = 1};
  vpi_put_delays(gate, &delays);
  vpi_release_handle(gate);
}
