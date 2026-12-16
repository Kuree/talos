// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 14.16.2: a clocking output drives one value, the last one
// driven. A drive through a virtual interface and a drive naming the
// instance's clocking block share the one driver of that output.

interface ifc(input bit clk);
  wire [3:0] q;
  clocking cb @(posedge clk);
    output q;
  endclocking
endinterface

module top;
  bit clk;
  ifc i0(clk);
  virtual ifc vi = i0;
  initial begin
    @(i0.cb);
    i0.cb.q <= 4'b0110;
    @(vi.cb);
    vi.cb.q <= 4'b1110;
  end
endmodule

// CHECK: simulation.driver.decl {{[0-9]+}} in {{[0-9]+}} drives {{[0-9]+}} : {{.*}} design hierarchy "top.i0.q" debug "clocking output" {{.*}} {simulation.virtual_interface_clocking_output = "top.ifc.cb.q", simulation.virtual_interface_member = "q"}
// CHECK-NOT: simulation.driver.decl
