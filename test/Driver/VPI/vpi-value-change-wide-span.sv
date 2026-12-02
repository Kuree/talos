// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O1 --vpi=read %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s

// IEEE 1800-2023 38.36.1 cbValueChange on wide objects, beyond
// vpi-value-change-wide.sv; every callback also calls vpi_get_value on the
// same object and format (38.15) and match=1 says the two agree.
// - top.mem[5], one 32-bit word of a 4096-word unpacked array (131072 bits in
//   one root): it fires for the writes to mem[5] only. The runtime keeps a
//   sample of just the watched bits of the root, not the array. The first
//   write has X and Z digits; the second writes 5 twice and delivers one
//   callback.
// - top.sw, an 80-bit signed variable, takes -5 and then the most negative
//   value: vpiDecStrVal signs it, vpiIntVal is the low 32 bits, vpiOctStrVal
//   is 27 digits. Writing the same value again at t=6 delivers nothing.
// - top.str, 88 bits, holds "Hello World" as vpiStringVal.
// - top.nw, 100 bits, is written by a nonblocking assignment on each clock
//   edge (t=5, t=15); it first goes from X to 0 at t=0.
// CHECK: nw t=0 hex 0000000000000000000000000 match=1
// CHECK-NEXT: mem[5] t=1 hex dead00xz match=1
// CHECK-NEXT: mem[5] t=2 hex 00000005 match=1
// CHECK-NEXT: sw t=3 dec -5 match=1
// CHECK-NEXT: sw t=3 int fffffffb match=1
// CHECK-NEXT: sw t=3 oct 377777777777777777777777773 match=1
// CHECK-NEXT: sw t=4 dec -604462909807314587353088 match=1
// CHECK-NEXT: sw t=4 int 00000000 match=1
// CHECK-NEXT: sw t=4 oct 200000000000000000000000000 match=1
// CHECK-NEXT: str t=5 str Hello World match=1
// CHECK-NEXT: nw t=5 hex 0000000400000000000000000 match=1
// CHECK-NEXT: nw t=15 hex 0000000800000000000000000 match=1
// CHECK-NOT: {{.}}

//--- design.sv
module top;
  logic clk = 0;
  logic [31:0] mem [4096];
  logic signed [79:0] sw;
  logic [87:0] str;
  logic [99:0] nw = 0;
  always #5 clk = ~clk;
  // A nonblocking assignment to a watched wide root (10.4.2).
  always @(posedge clk) nw <= nw + (100'h1 << 70);
  initial begin
    mem[4] = 4;
    mem[6] = 6;
    #1 mem[4] = 40;
    mem[6] = 60;
    mem[5] = 32'hdead00xz;
    #1 mem[5] = 5;
    mem[5] = 5;
    mem[7] = 7;
    #1 sw = -80'sd5;
    #1 sw = 80'sh8000_0000_0000_0000_0000;
    #1 str = "Hello World";
    #1 sw = 80'sh8000_0000_0000_0000_0000;
    #18 $finish;
  end
endmodule

//--- plugin.c
#include "vpi_user.h"
#include <stdio.h>
#include <string.h>

static const char *name_of(PLI_INT32 format) {
  switch (format) {
  case vpiVectorVal: return "vec";
  case vpiBinStrVal: return "bin";
  case vpiHexStrVal: return "hex";
  case vpiDecStrVal: return "dec";
  case vpiIntVal: return "int";
  case vpiScalarVal: return "scalar";
  case vpiOctStrVal: return "oct";
  case vpiStringVal: return "str";
  case vpiRealVal: return "real";
  case vpiTimeVal: return "time";
  default: return "?";
  }
}

// Print the value delivered to the callback and whether vpi_get_value on the
// same object and format returns the same.
static PLI_INT32 changed(p_cb_data data) {
  PLI_INT32 format = data->value->format;
  s_vpi_value again = {format, {0}};
  int match = 0;
  printf("%s t=%u %s", (const char *)data->user_data, data->time->low,
         name_of(format));
  vpi_get_value(data->obj, &again);
  switch (format) {
  case vpiVectorVal: {
    int words = (vpi_get(vpiSize, data->obj) + 31) / 32;
    match = !memcmp(data->value->value.vector, again.value.vector,
                    words * sizeof(s_vpi_vecval));
    for (int i = words - 1; i >= 0; i--)
      printf(" %08x/%08x", data->value->value.vector[i].aval,
             data->value->value.vector[i].bval);
    break;
  }
  case vpiIntVal:
    match = data->value->value.integer == again.value.integer;
    printf(" %08x", (unsigned)data->value->value.integer);
    break;
  case vpiScalarVal:
    match = data->value->value.scalar == again.value.scalar;
    printf(" %d", data->value->value.scalar);
    break;
  case vpiRealVal:
    match = data->value->value.real == again.value.real;
    // Only the match: the rounding of a wide value is the platform's.
    printf(" (value not printed)");
    break;
  case vpiTimeVal:
    match = data->value->value.time->low == again.value.time->low &&
            data->value->value.time->high == again.value.time->high;
    printf(" %08x%08x", data->value->value.time->high,
           data->value->value.time->low);
    break;
  default:
    match = !strcmp(data->value->value.str, again.value.str);
    printf(" %s", data->value->value.str);
    break;
  }
  printf(" match=%d\n", match);
  return 0;
}

static void watch(vpiHandle object, PLI_INT32 format, const char *label) {
  static s_vpi_time time = {vpiSimTime, 0, 0, 0};
  static s_vpi_value value[16];
  static int used;
  value[used].format = format;
  s_cb_data cb = {cbValueChange, changed, object, &time, &value[used++], 0,
                  (PLI_BYTE8 *)label};
  s_vpi_error_info info;
  if (!vpi_register_cb(&cb) && vpi_chk_error(&info))
    printf("%s refused: %s\n", label, info.message);
}

static PLI_INT32 start(p_cb_data data) {
  (void)data;
  vpiHandle mem = vpi_handle_by_name((PLI_BYTE8 *)"top.mem", 0);
  watch(vpi_handle_by_index(mem, 5), vpiHexStrVal, "mem[5]");
  vpiHandle sw = vpi_handle_by_name((PLI_BYTE8 *)"top.sw", 0);
  watch(sw, vpiDecStrVal, "sw");
  watch(sw, vpiIntVal, "sw");
  watch(sw, vpiOctStrVal, "sw");
  watch(vpi_handle_by_name((PLI_BYTE8 *)"top.str", 0), vpiStringVal, "str");
  watch(vpi_handle_by_name((PLI_BYTE8 *)"top.nw", 0), vpiHexStrVal, "nw");
  return 0;
}

static void startup(void) {
  s_cb_data cb = {cbStartOfSimulation, start, 0, 0, 0, 0, 0};
  vpi_register_cb(&cb);
}
void (*vlog_startup_routines[])(void) = {startup, 0};
