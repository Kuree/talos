// RUN: not talos -emit-sim %s -o - 2>&1 | FileCheck %s

// IEEE 1800-2023 14.5: a clocking output may name a signal of a nested
// instance. A drive through a virtual interface used to write the signal of
// the interface with the same last name, `q` here, or with the name of the
// clockvar, `joined`. A virtual interface cannot reach these signals.

interface leaf;
  logic q;
endinterface

interface ifc(input bit clk);
  leaf u();
  logic q, a, b;
  logic [1:0] joined;
  clocking cb @(posedge clk);
    output nested = u.q;
    output joined = {a, b};
  endclocking
endinterface

module top;
  bit clk;
  ifc i0(clk);
  virtual ifc vi = i0;
  // CHECK: error: a clocking output driven through a virtual interface must name a signal of the interface or constant bits of one
  initial vi.cb.nested <= 1'b1;
  // CHECK: error: a clocking output driven through a virtual interface must name a signal of the interface or constant bits of one
  initial vi.cb.joined <= 2'b11;
endmodule
