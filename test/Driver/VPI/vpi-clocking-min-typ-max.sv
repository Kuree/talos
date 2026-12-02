// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang %target_pic -c %t/probe.c -I%resource_dir/include -o %t/probe.o
// RUN: talos --std=1800-2023 --top=top --timing=min --vpi=read -O3 --execution-tier=native %t/top.sv %t/probe.o -o %t/min.exe
// RUN: %t/min.exe | FileCheck %s --check-prefix=MIN
// RUN: talos --std=1800-2023 --top=top --timing=typ --vpi=full -O3 --execution-tier=bytecode %t/top.sv %t/probe.o -o %t/typ.exe
// RUN: %t/typ.exe | FileCheck %s --check-prefix=TYP
// RUN: talos --std=1800-2023 --top=top --timing=max --vpi=read -O3 --execution-tier=native %t/top.sv %t/probe.o -o %t/max.exe
// RUN: %t/max.exe | FileCheck %s --check-prefix=MAX

// MIN: operands=1,1 decompile=1
// MIN-NEXT: input=2 output=1 width=8
// MIN-NEXT: mixed_input=r:0.1 mixed_output=i:4 operands=1 decompile=1
// TYP: operands=1,1 decompile=1
// TYP-NEXT: input=9 output=5 width=32
// TYP-NEXT: mixed_input=i:3 mixed_output=r:0.005 operands=1 decompile=1
// MAX: operands=1,1 decompile=1
// MAX-NEXT: input=15 output=9 width=6
// MAX-NEXT: mixed_input=r:2 mixed_output=i:10 operands=1 decompile=1

//--- top.sv
module top;
  timeunit 1ns/1ns;
  logic clk, data;
  clocking sample @(posedge clk);
    default input #(8'd2 : (4'd4 : 8'd8 : 9'd11) + 32'd1 : 6'd15) output #(1 : 5 : 9);
    output data;
  endclocking
  clocking mixed @(posedge clk);
    default input #(100ps : 3 : (1 : 7ps : 2ns)) output #(4 : 5ps : 10);
    output data;
  endclocking

  import "DPI-C" context function void probe();
  initial begin probe(); $finish; end
endmodule

//--- probe.c
#include "sv_vpi_user.h"
#include <stdio.h>
#include <string.h>

static int value(vpiHandle expression) {
  if (!expression)
    return -1;
  s_vpi_value v = {.format = vpiIntVal, .value.integer = -1};
  vpi_get_value(expression, &v);
  return v.value.integer;
}

static int operands(vpiHandle expression, int first, int last) {
  if (!expression || vpi_get(vpiOpType, expression) != vpiMinTypMaxOp)
    return 0;
  vpiHandle iterator = vpi_iterate(vpiOperand, expression);
  if (!iterator)
    return 0;
  vpiHandle min = vpi_scan(iterator);
  vpiHandle typ = vpi_scan(iterator);
  vpiHandle max = vpi_scan(iterator);
  return value(min) == first && typ && value(max) == last && !vpi_scan(iterator);
}

static void clocking_delays(char *name, vpiHandle *input, vpiHandle *output) {
  vpiHandle clock = vpi_handle_by_name(name, 0);
  *input = *output = 0;
  if (clock) {
    vpiHandle control = vpi_handle(vpiInputSkew, clock);
    if (control && vpi_get(vpiType, control) == vpiDelayControl)
      *input = vpi_handle(vpiDelay, control);
    vpiHandle iterator = vpi_iterate(vpiClockingIODecl, clock);
    vpiHandle io = iterator ? vpi_scan(iterator) : 0;
    if (io)
      *output = vpi_handle(vpiOutputSkew, io);
  }
}

static void print_mixed_value(vpiHandle expression) {
  s_vpi_value v = {.format = vpiObjTypeVal};
  if (expression)
    vpi_get_value(expression, &v);
  if (v.format == vpiRealVal)
    printf("r:%g", v.value.real);
  else if (v.format == vpiIntVal)
    printf("i:%d", v.value.integer);
  else
    printf("unavailable");
}

static int time_operand(vpiHandle operation, int index) {
  if (!operation || vpi_get(vpiOpType, operation) != vpiMinTypMaxOp)
    return 0;
  vpiHandle iterator = vpi_iterate(vpiOperand, operation);
  if (!iterator)
    return 0;
  vpiHandle literal;
  do {
    literal = vpi_scan(iterator);
  } while (literal && index--);
  return literal && vpi_get(vpiConstType, literal) == vpiTimeConst;
}

void probe(void) {
  vpiHandle input, output;
  clocking_delays("top.sample", &input, &output);
  const char *text = input ? vpi_get_str(vpiDecompile, input) : 0;
  int nested = text && strstr(text, " : (") && strstr(text, ") + ");
  printf("operands=%d,%d decompile=%d\n", operands(input, 2, 15),
         operands(output, 1, 9), nested);
  printf("input=%d output=%d width=%d\n", value(input), value(output),
         input ? vpi_get(vpiSize, input) : -1);
  clocking_delays("top.mixed", &input, &output);
  text = input ? vpi_get_str(vpiDecompile, input) : 0;
  int mixed_spelling = text && strstr(text, "100ps") && strstr(text, " : (") &&
                       strstr(text, "7ps") && strstr(text, "2ns");
  printf("mixed_input=");
  print_mixed_value(input);
  printf(" mixed_output=");
  print_mixed_value(output);
  printf(" operands=%d decompile=%d\n", time_operand(input, 0) && time_operand(output, 1),
         mixed_spelling);
}
