// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O1 --vpi=read %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s

// IEEE 1800-2023 38.36.1: cbValueChange occurs "After value change on some
// variables, any expression, or terminal or after execution of an event
// statement. Specifically excluded are class objects, dynamic arrays, strings,
// queues, and associative arrays." A packed variable wider than 64 bits and
// an element of a wide packed array are none of those.
// top.w (100 bits) is watched whole in eight formats, and each callback also
// calls vpi_get_value on the same object and format (38.15): match=1 says the
// delivered value is what vpi_get_value returns. The unknown bits of the t=3
// value are X and Z. Writing the value again at t=4 changes nothing and
// delivers nothing.
// top.arr is 176 bits. Registrations on it grow the watched span of its root:
// arr[0][0] (bits 0-21, a 22-bit packed struct) first, then arr[0][2] (bits
// 44-65, crossing a 64-bit word boundary), then arr[1] (88 bits at bit 88).
// Each fires only when its own bits change: the payload write to arr[1][3]
// at t=5 reaches arr[1] only, the arr[0][0] writes at t=5 reach arr[0][0]
// only (payload, then the X tag, one callback each), the write at t=7 reaches
// arr[0][2] only and the tag write at t=8 reaches arr[1] only.
// The 128-bit array of packed unions fires words[1] for a write through a
// member of the union at t=6, and neither words[1] nor words[3] for the write
// to words[2] at t=6. The two arrays are first assigned zero at t=0 (X to 0).
// The native tier accepts the watch under --vpi=read; with --vpi=full it needs
// a certified publishing writer, and the bytecode run
// (vpi-value-change-wide-bytecode.test) needs none.
// CHECK: arr[0][0] t=0 bin 0000000000000000000000 match=1
// CHECK-NEXT: arr[0][0] t=0 vec 00000000/00000000 match=1
// CHECK-NEXT: arr[0][2] t=0 bin 0000000000000000000000 match=1
// CHECK-NEXT: arr[1] t=0 hex 0000000000000000000000 match=1
// CHECK-NEXT: arr[1] t=0 vec 00000000/00000000 00000000/00000000 00000000/00000000 match=1
// CHECK-NEXT: words[1] t=0 hex 00000000 match=1
// CHECK-NEXT: words[3] t=0 hex 00000000 match=1
// CHECK-NEXT: w t=1 vec 0000000f/00000000 01234567/00000000 89abcdef/00000000 01234567/00000000 match=1
// CHECK-NEXT: w t=1 bin 1111000000010010001101000101011001111000100110101011110011011110111100000001001000110100010101100111 match=1
// CHECK-NEXT: w t=1 hex f0123456789abcdef01234567 match=1
// CHECK-NEXT: w t=1 dec 1188774562880695127621215929703 match=1
// CHECK-NEXT: w t=1 int 01234567 match=1
// CHECK-NEXT: w t=1 scalar 1 match=1
// CHECK-NEXT: w t=1 real (value not printed) match=1
// CHECK-NEXT: w t=1 time 89abcdef01234567 match=1
// CHECK-NEXT: w t=2 vec 00000007/00000000 01234567/00000000 89abcdef/00000000 01234567/00000000 match=1
// CHECK-NEXT: w t=2 bin 0111000000010010001101000101011001111000100110101011110011011110111100000001001000110100010101100111 match=1
// CHECK-NEXT: w t=2 hex 70123456789abcdef01234567 match=1
// CHECK-NEXT: w t=2 dec 554949262766580426872864327015 match=1
// CHECK-NEXT: w t=2 int 01234567 match=1
// CHECK-NEXT: w t=2 scalar 1 match=1
// CHECK-NEXT: w t=2 real (value not printed) match=1
// CHECK-NEXT: w t=2 time 89abcdef01234567 match=1
// CHECK-NEXT: w t=3 vec 00000006/00000003 00000000/00000000 00000000/00000000 00000005/00000000 match=1
// CHECK-NEXT: w t=3 bin 01xz000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000101 match=1
// CHECK-NEXT: w t=3 hex X000000000000000000000005 match=1
// CHECK-NEXT: w t=3 dec x match=1
// CHECK-NEXT: w t=3 int 00000005 match=1
// CHECK-NEXT: w t=3 scalar 1 match=1
// CHECK-NEXT: w t=3 real (value not printed) match=1
// CHECK-NEXT: w t=3 time 0000000000000005 match=1
// CHECK-NEXT: arr[1] t=5 hex 00001c0000000000000000 match=1
// CHECK-NEXT: arr[1] t=5 vec 0000001c/00000000 00000000/00000000 00000000/00000000 match=1
// CHECK-NEXT: arr[0][0] t=5 bin 0000000000000000000101 match=1
// CHECK-NEXT: arr[0][0] t=5 vec 00000005/00000000 match=1
// CHECK-NEXT: arr[0][0] t=5 bin xxxx000000000000000101 match=1
// CHECK-NEXT: arr[0][0] t=5 vec 003c0005/003c0000 match=1
// CHECK-NEXT: words[1] t=6 hex 00001234 match=1
// CHECK-NEXT: arr[0][2] t=7 bin 0000111111111111111111 match=1
// CHECK-NEXT: arr[1] t=8 hex 00001c0000000000240000 match=1
// CHECK-NEXT: arr[1] t=8 vec 0000001c/00000000 00000000/00000000 00240000/00000000 match=1
// CHECK-NOT: {{.}}

//--- design.sv
typedef struct packed {
  logic [3:0] tag;
  logic [17:0] payload;
} hdr_t;
typedef union packed {
  logic [31:0] raw;
  struct packed {logic [15:0] hi, lo;} half;
} word_u;
module top;
  logic [99:0] w;
  hdr_t [1:0][3:0] arr;
  word_u [3:0] words;
  initial begin
    arr = '0;
    words = '0;
    #1 w = 100'hf0123456789abcdef01234567;
    #1 w[99] = 1'b0;
    #1 w = {4'b01xz, 96'h5};
    #1 w = {4'b01xz, 96'h5};
    #1 begin
      arr[1][3].payload = 18'h7;
      arr[0][0].payload = 18'h5;
      arr[0][0].tag = 4'hx;
    end
    #1 begin
      words[2].raw = 32'hdeadbeef;
      words[1].half.lo = 16'h1234;
    end
    #1 arr[0][2].payload = 18'h3ffff;
    #1 arr[1][0].tag = 4'h9;
    #1 $finish;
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
  vpiHandle w = vpi_handle_by_name((PLI_BYTE8 *)"top.w", 0);
  watch(w, vpiVectorVal, "w");
  watch(w, vpiBinStrVal, "w");
  watch(w, vpiHexStrVal, "w");
  watch(w, vpiDecStrVal, "w");
  watch(w, vpiIntVal, "w");
  watch(w, vpiScalarVal, "w");
  watch(w, vpiRealVal, "w");
  watch(w, vpiTimeVal, "w");
  vpiHandle arr = vpi_handle_by_name((PLI_BYTE8 *)"top.arr", 0);
  vpiHandle row = vpi_handle_by_index(arr, 0);
  vpiHandle first = vpi_handle_by_index(row, 0);
  watch(first, vpiBinStrVal, "arr[0][0]");
  watch(first, vpiVectorVal, "arr[0][0]");
  // The span of the root grows: bits 44-65 cross a word boundary, and the
  // 88-bit element at bit 88 is wider than a word.
  watch(vpi_handle_by_index(row, 2), vpiBinStrVal, "arr[0][2]");
  watch(vpi_handle_by_index(arr, 1), vpiHexStrVal, "arr[1]");
  watch(vpi_handle_by_index(arr, 1), vpiVectorVal, "arr[1]");
  vpiHandle words = vpi_handle_by_name((PLI_BYTE8 *)"top.words", 0);
  watch(vpi_handle_by_index(words, 1), vpiHexStrVal, "words[1]");
  watch(vpi_handle_by_index(words, 3), vpiHexStrVal, "words[3]");
  return 0;
}

static void startup(void) {
  s_cb_data cb = {cbStartOfSimulation, start, 0, 0, 0, 0, 0};
  vpi_register_cb(&cb);
}
void (*vlog_startup_routines[])(void) = {startup, 0};
