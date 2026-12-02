// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang %target_pic -c %t/probe.c -I%resource_dir/include -o %t/probe.o
// RUN: talos --std=1800-2023 --top=top --vpi=read -O3 --execution-tier=native %t/top.sv %t/probe.o -o %t/native.exe
// RUN: %t/native.exe | FileCheck %s
// RUN: talos --std=1800-2023 --top=top --vpi=full -O3 --execution-tier=bytecode %t/top.sv %t/probe.o -o %t/bytecode.exe
// RUN: %t/bytecode.exe | FileCheck %s

// CHECK: input_default=1 output_default=1 inherited=1 explicit_time=1 explicit_real=1

//--- top.sv
module top;
  timeunit 1ns/1ns;
  logic clk, in_data, out_data, real_skew_data;
  clocking sample @(posedge clk);
    default input #100ps output #1ns;
    input in_data;
    output #1fs out_data;
    output #2.50 real_skew_data;
  endclocking

  import "DPI-C" context function void probe();
  initial begin probe(); $finish; end
endmodule

//--- probe.c
#include "sv_vpi_user.h"
#include <stdio.h>
#include <string.h>

static vpiHandle delay(vpiHandle control) {
  return control && vpi_get(vpiType, control) == vpiDelayControl
             ? vpi_handle(vpiDelay, control) : 0;
}

static int check(vpiHandle literal, int type, const char *spelling, double expected) {
  if (!literal || vpi_get(vpiType, literal) != vpiConstant ||
      vpi_get(vpiConstType, literal) != type)
    return 0;
  const char *text = vpi_get_str(vpiDecompile, literal);
  if (!text || strcmp(text, spelling))
    return 0;
  s_vpi_value value = {.format = vpiObjTypeVal};
  vpi_get_value(literal, &value);
  if (vpi_chk_error(0) || value.format != vpiRealVal)
    return 0;
  double difference = value.value.real - expected;
  return difference > -1e-12 && difference < 1e-12;
}

void probe(void) {
  vpiHandle clock = vpi_handle_by_name("top.sample", 0);
  int input_default = 0, output_default = 0, inherited = 0;
  int explicit_time = 0, explicit_real = 0;
  if (clock) {
    input_default = check(delay(vpi_handle(vpiInputSkew, clock)), vpiTimeConst, "100ps", 0.1);
    output_default = check(delay(vpi_handle(vpiOutputSkew, clock)), vpiTimeConst, "1ns", 1.0);
    vpiHandle iterator = vpi_iterate(vpiClockingIODecl, clock);
    for (vpiHandle io; iterator && (io = vpi_scan(iterator));) {
      int direction = vpi_get(vpiDirection, io);
      if (direction == vpiInput)
        inherited = check(delay(vpi_handle(vpiInputSkew, io)), vpiTimeConst, "100ps", 0.1);
      if (direction == vpiOutput) {
        vpiHandle skew = vpi_handle(vpiOutputSkew, io);
        explicit_time |= check(skew, vpiTimeConst, "1fs", 1e-6);
        explicit_real |= check(skew, vpiRealConst, "2.50", 2.5);
      }
    }
  }
  printf("input_default=%d output_default=%d inherited=%d explicit_time=%d explicit_real=%d\n",
         input_default, output_default, inherited, explicit_time, explicit_real);
}
