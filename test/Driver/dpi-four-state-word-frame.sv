// RUN: %split-file %s %t
// RUN: %target_clang %target_pic -I%resource_dir/include -I%source_root/runtime/include -c %t/host.c -o %t/host.o
// RUN: talos -O3 --vpi=off --mlir-verify-each %t/design.sv %t/host.o -o %t.exe && %t.exe | FileCheck %s
// RUN: talos -O0 --native-scheduler=generic --vpi=off %t/design.sv %t/host.o -o %t.ref && %t.ref | FileCheck %s

// CHECK: default=1zzz 17
// CHECK-NEXT: replacement=xz01 23

//--- design.sv
module word_frame;
  import "DPI-C" function int transform(input logic [63:0] value,
                                        input bit tag, inout logic [3:0] data);
  import "DPI-C" context function int replace_transform();
  logic [3:0] data = 4'b1x0z;
  logic [63:0] value = {4'bxz10, 56'b0, 4'b01zx};
  initial begin
    int result;
    result = transform(value, 1, data);
    $display("default=%b %0d", data, result);
    if (replace_transform() != 0) $fatal;
    result = transform(value, 1, data);
    $display("replacement=%b %0d", data, result);
    $finish;
  end
endmodule

//--- host.c
#include "svdpi.h"
#include "talos/Runtime/Runtime.h"
extern talos_rt_context *talos_rt_v1_dpi_current_context(void);

int32_t transform(const svLogicVecVal *v, svBit tag, svLogicVecVal *data) {
  if (v[1].aval != 0xa0000000 || v[1].bval != 0xc0000000 ||
      v[0].aval != 5 || v[0].bval != 3 || !tag ||
      data[0].aval != 12 || data[0].bval != 5)
    return -1;
  data[0].aval = 8;
  data[0].bval = 7;
  return 17;
}
static talos_rt_status replacement(talos_rt_context *ctx, uint32_t id,
    const talos_rt_import_input_v1 *in, uint32_t ni,
    talos_rt_import_output_v1 *out, uint32_t no, void *user) {
  if (ni != 3 || no != 2 || !in[0].unknown || in[1].unknown ||
      !in[2].unknown || out[0].unknown || !out[1].unknown ||
      *in[0].unknown != UINT64_C(0xc000000000000003) ||
      *in[0].value != UINT64_C(0x6000000000000006) ||
      *in[1].value != 1 || *in[2].value != 15 || *in[2].unknown != 7 ||
      *out[0].value || *out[1].value || *out[1].unknown)
    return TALOS_RT_ARGUMENT_MISMATCH;
  *out[0].value = 23;
  *out[1].value = 5;
  *out[1].unknown = 12;
  return TALOS_RT_OK;
}
int32_t replace_transform(void) {
  return talos_rt_v1_context_register_import(talos_rt_v1_dpi_current_context(),
      talos_rt_v1_import_id((const uint8_t *)"transform", 9), replacement, 0);
}
