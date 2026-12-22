// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang %target_pic -c %t/probe.c -I%resource_dir/include -o %t/probe.o
// RUN: talos --top=top --vpi=read -O3 --execution-tier=native %t/top.sv %t/probe.o -o %t/native.exe
// RUN: %t/native.exe | FileCheck %s
// RUN: talos --top=top --vpi=full -O1 --execution-tier=bytecode %t/top.sv %t/probe.o -o %t/bytecode.exe
// RUN: %t/bytecode.exe | FileCheck %s

// A clocking skew may be a real parameter (IEEE 1800-2023 14.4). The skew of the
// clocking signal is then that parameter (37.48).

// CHECK: wide=2.25 single=1.50 count=2
// CHECK: 6500 single
// CHECK: 7250 wide

//--- top.sv
`timescale 1ns/1ps
module sub #(parameter real D = 1.0, parameter shortreal S = 1.5) (input clk);
  logic wide, single;
  clocking cb @(posedge clk);
    output #D wide;
    output #S single;
  endclocking
  import "DPI-C" context function void probe();
  initial begin
    probe();
    @(cb);
    cb.wide <= 1;
    cb.single <= 1;
  end
  always @(wide) $display("%0t wide", $realtime);
  always @(single) $display("%0t single", $realtime);
endmodule

module top;
  bit clk;
  sub #(2.25) s (clk);
  initial begin
    #5 clk = 1;
    #20 $finish(0);
  end
endmodule

//--- probe.c
#include "sv_vpi_user.h"
#include <stdio.h>
#include <string.h>

void probe(void) {
  double wide = 0, single = 0;
  int count = 0;
  vpiHandle clock = vpi_handle_by_name("top.s.cb", 0);
  vpiHandle iterator = clock ? vpi_iterate(vpiClockingIODecl, clock) : 0;
  for (vpiHandle io; iterator && (io = vpi_scan(iterator));) {
    vpiHandle skew = vpi_handle(vpiOutputSkew, io);
    if (!skew || vpi_get(vpiType, skew) != vpiParameter)
      continue;
    s_vpi_value value = {.format = vpiRealVal};
    vpi_get_value(skew, &value);
    if (vpi_chk_error(0))
      continue;
    ++count;
    if (!strcmp(vpi_get_str(vpiName, io), "wide"))
      wide = value.value.real;
    else
      single = value.value.real;
  }
  printf("wide=%.2f single=%.2f count=%d\n", wide, single, count);
  fflush(stdout);
}
