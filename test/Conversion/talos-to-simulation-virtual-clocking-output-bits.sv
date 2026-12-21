// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 14.3, 14.16: a clocking output associated with bits of a
// signal drives only those bits, also through a virtual interface, which used
// to refuse it. The driver of a net has only the selected bits, and drives
// through the handle and by name share it.

interface ifc(input bit clk);
  logic [7:0] v;
  wire [7:0] n;
  clocking cb @(posedge clk);
    output high = v[7:4];
    output bits = n[5:4];
  endclocking
endinterface

module top;
  bit clk;
  ifc i0(clk);
  virtual ifc vi = i0;
  initial begin
    @(vi.cb);
    vi.cb.high <= 4'b1010;
    vi.cb.bits <= 2'b10;
    i0.cb.bits <= 2'b01;
    i0.cb.high[5] <= 1'b1;
  end
endmodule

// CHECK: simulation.driver.decl {{.*}} hierarchy "top.i0.n" debug "clocking output" <{driven_low = 4 : i64, driven_width = 2 : i64}> {simulation.virtual_interface_clocking_output = "top.ifc.cb.bits", simulation.virtual_interface_member = "n"}
// CHECK-NOT: simulation.driver.decl {{.*}} hierarchy "top.i0.n"
// CHECK-DAG: simulation.ref.extract {{.*}} from 4 : !simulation.ref<!simulation.packed_array<7 : 0 x !simulation.logic<1>>> -> !simulation.ref<!simulation.packed_array<7 : 4 x !simulation.logic<1>>>
// CHECK-DAG: simulation.driver.extract {{.*}} from 4 : !simulation.driver<!simulation.packed_array<7 : 0 x !simulation.logic<1>>> -> !simulation.driver<!simulation.packed_array<5 : 4 x !simulation.logic<1>>>
