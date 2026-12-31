// RUN: %split-file %s %t
// RUN: cd %t && %target_clang %target_pic -c read.c -I%resource_dir/include -o read.o
// RUN: cd %t && talos -O3 --vpi=read design.sv read.o -o sim && ./sim | FileCheck %s
// RUN: cd %t && talos -O3 --vpi=full --execution-tier=bytecode design.sv read.o -o sim && ./sim | FileCheck %s

// Table 38-2 orders each delay before its reject and error limits.
// CHECK: active 7 7 7
// CHECK-NEXT: corners 5 7 9 5 7 9 5 7 9
// CHECK-NEXT: active 6 2 4
// CHECK-NEXT: corners 4 6 8 1 2 3 3 4 5
// CHECK-NEXT: active 7 3 5
// CHECK-NEXT: corners 5 7 9 2 3 4 4 5 6

//--- design.sv
`timescale 1ns/1ns
module leaf(input wire a, output wire y);
  assign y = a;
  specify (a => y) = (5:7:9); endspecify
endmodule
module top;
  bit a;
  wire y;
  leaf u(a, y);
  import "DPI-C" context function void read_path();
  initial begin
    #1 read_path();
    #1 $sdf_annotate("path.sdf");
    read_path();
    #1 $sdf_annotate("inc.sdf");
    read_path();
    #10 a = 1;
  end
endmodule

//--- path.sdf
(DELAYFILE (SDFVERSION "4.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "leaf") (INSTANCE u)
    (DELAY (ABSOLUTE (IOPATH a y ((4:6:8) (1:2:3) (3:4:5)))))))

//--- inc.sdf
(DELAYFILE (SDFVERSION "4.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "leaf") (INSTANCE u)
    (DELAY (INCREMENT (IOPATH a y (1))))))

//--- read.c
#include "sv_vpi_user.h"
#include <stdio.h>

void read_path(void) {
  vpiHandle u = vpi_handle_by_name("top.u", 0);
  vpiHandle paths = vpi_iterate(vpiModPath, u);
  vpiHandle path = vpi_scan(paths);
  for (int mtm = 0; mtm <= 1; ++mtm) {
    s_vpi_time times[9] = {0};
    s_vpi_delay delays = {.da = times, .no_of_delays = 1,
                          .time_type = vpiSimTime, .pulsere_flag = 1,
                          .mtm_flag = mtm};
    vpi_get_delays(path, &delays);
    printf("%s", mtm ? "corners" : "active");
    for (int i = 0; i < (mtm ? 9 : 3); ++i)
      printf(" %u", times[i].low);
    puts("");
  }
  vpi_release_handle(path);
  vpi_release_handle(paths);
  vpi_release_handle(u);
}
