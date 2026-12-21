// RUN: talos -emit-sim %s -o - | FileCheck %s

// Each drive through a virtual interface branches on the instance the handle
// selects. The search for the clocking event a drive follows visits each
// block once; following every path, it took 3 times longer for each drive.

interface ifc(input bit clk);
  logic a;
  clocking cb @(posedge clk);
    output a;
  endclocking
endinterface

module top;
  bit clk;
  ifc i0(clk), i1(clk), i2(clk);
  virtual ifc vi = i0;
  initial begin
    @(vi.cb);
    vi.cb.a <= 1;
    vi.cb.a <= 1;
    vi.cb.a <= 1;
    vi.cb.a <= 1;
    vi.cb.a <= 1;
    vi.cb.a <= 1;
    vi.cb.a <= 1;
    vi.cb.a <= 1;
    vi.cb.a <= 1;
    vi.cb.a <= 1;
    vi.cb.a <= 1;
    vi.cb.a <= 1;
    vi.cb.a <= 1;
    vi.cb.a <= 1;
    vi.cb.a <= 1;
    vi.cb.a <= 1;
    vi.cb.a <= 1;
    vi.cb.a <= 1;
    vi.cb.a <= 1;
    vi.cb.a <= 1;
    vi.cb.a <= 1;
    vi.cb.a <= 1;
    vi.cb.a <= 1;
    vi.cb.a <= 1;
  end
endmodule

// CHECK-COUNT-24: simulation.spawn @{{.*}}clocking_output
// CHECK-NOT: simulation.spawn @{{.*}}clocking_output
