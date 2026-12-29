// RUN: %talos --std=1800-2023 --vpi=read -emit-sim %s | FileCheck %s
// RUN: %talos --std=1800-2023 --vpi=full -emit-sim %s | FileCheck %s

// IEEE 1800-2023 35.5.6.1, 37.13, H.8.6: a DPI open-array formal has no static
// storage layout or SystemVerilog activation frame, so VPI lowering retains its
// IODecl reflection without emitting a simulation.vpi_local.decl or leaking
// !simulation.dpi_open_array into finalized simulation IR.

// CHECK-NOT: !simulation.dpi_open_array
// CHECK: simulation.vpi_local.decl @{{.*}} hierarchy "top.consume.scale" debug "scale" : i32
// CHECK-NEXT: simulation.vpi_object.anchor @[[IO_SCALE:__talos_vpi_formal_[0-9]+]] {{.*}} type 28 {{.*}} debug "scale"
// CHECK: simulation.vpi_relation.decl <kind = symbol, symbol = @[[IO_SCALE]]> selector 102
// CHECK: simulation.vpi_object.anchor @[[IO_X:__talos_vpi_formal_[0-9]+]] {{.*}} type 28 {{.*}} debug "x" <{vpi_type = #simulation.vpi_type<kind = unpacked_open_array,
// CHECK-NEXT: simulation.vpi_relation.decl <kind = symbol, symbol = @[[IO_X]]> selector 127
// CHECK: simulation.vpi_object.anchor @[[IO_P:__talos_vpi_formal_[0-9]+]] {{.*}} type 28 {{.*}} debug "p" <{vpi_type = #simulation.vpi_type<kind = packed_open_array,
// CHECK-NEXT: simulation.vpi_relation.decl <kind = symbol, symbol = @[[IO_P]]> selector 127
// CHECK: simulation.vpi_object.anchor @[[IO_ARR:__talos_vpi_formal_[0-9]+]] {{.*}} type 28 {{.*}} debug "arr" <{vpi_type = #simulation.vpi_type<kind = unpacked_array, {{.*}} range = [0, 2], children = [#simulation.vpi_type<kind = packed_open_array,
// CHECK-NEXT: simulation.vpi_relation.decl <kind = symbol, symbol = @[[IO_ARR]]> selector 127

module top;
  import "DPI-C" function int consume(
      input int scale,
      input int x[],
      input bit [] p,
      inout logic [] arr[0:2]);
  import "DPI-C" function int unnamed_open(input bit []);
  int a[2];
  bit [7:0] pv;
  logic [3:0] lv[0:2];
  int r;
  initial begin
    r = consume(2, a, pv, lv);
    r = unnamed_open(pv);
  end
endmodule
