// RUN: %split-file %s %t
// RUN: %target_clang %target_pic -I%resource_dir/include -I%source_root/runtime/include -c %t/host.c -o %t/host.o
// RUN: talos -O3 --two-state --vpi=off --mlir-verify-each %t/design.sv %t/host.o -o %t/fast
// RUN: %t/fast | FileCheck %s
// RUN: talos -O0 --two-state --vpi=off %t/design.sv %t/host.o -o %t/ref
// RUN: %t/ref | FileCheck %s
// RUN: talos -O3 --two-state --vpi=off --dump-ir-after=materialize-native-eval-transactions --dump-ir-path=%t/lowered.mlir %t/design.sv %t/host.o -o %t/model
// RUN: FileCheck %s --check-prefix=IR < %t/lowered.mlir

// CHECK: default=-7,-5,19
// CHECK-NEXT: replacement=42,16,29
// IR: llvm.call @talos_rt_v1_import_call_words(

//--- design.sv
module word_frame;
  import "DPI-C" function byte mix(input longint x, inout shortint y,
                                    output bit [4:0] z);
  import "DPI-C" context function int replace_mix();
  shortint y = -8;
  bit [4:0] z;
  byte result;
  initial begin
    result = mix(-9, y, z);
    $display("default=%0d,%0d,%0d", result, y, z);
    if (replace_mix() != 0) $fatal;
    result = mix(-9, y, z);
    $display("replacement=%0d,%0d,%0d", result, y, z);
    $finish;
  end
endmodule

//--- host.c
#include "svdpi.h"
#include "talos/Runtime/Runtime.h"

extern talos_rt_context *talos_rt_v1_dpi_current_context(void);
static int token;

int8_t mix(int64_t x, int16_t *y, svBitVecVal *z) {
  *y += 3;
  *z = 19;
  return x == -9 ? -7 : 0;
}

static talos_rt_status replacement(talos_rt_context *ctx, uint32_t id,
    const talos_rt_import_input_v1 *in, uint32_t ni,
    talos_rt_import_output_v1 *out, uint32_t no, void *user) {
  if (user != &token || ni != 3 || no != 3 || in[0].bit_width != 64 ||
      in[1].bit_width != 16 || in[1].flags != TALOS_RT_DBREG_SIGNED ||
      in[2].bit_width != 5 || out[0].bit_width != 8 ||
      out[1].bit_width != 16 || out[2].bit_width != 5 || out[2].unknown ||
      *in[0].value != (uint64_t)-9 || (int16_t)*in[1].value != -5 ||
      *out[0].value || *out[1].value || *out[2].value)
    return TALOS_RT_ARGUMENT_MISMATCH;
  *out[0].value = 0x12a;
  *out[1].value = 16;
  *out[2].value = 61;
  return TALOS_RT_OK;
}

int32_t replace_mix(void) {
  return talos_rt_v1_context_register_import(talos_rt_v1_dpi_current_context(),
      talos_rt_v1_import_id((const uint8_t *)"mix", 3), replacement, &token);
}
