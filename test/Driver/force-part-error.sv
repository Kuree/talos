// RUN: not talos -DFORCE %s -o %t 2>&1 | FileCheck %s --check-prefix=FORCE
// RUN: not talos -DRELEASE %s -o %t 2>&1 | FileCheck %s --check-prefix=RELEASE
// RUN: not talos -DOUTSIDE %s -o %t 2>&1 | FileCheck %s --check-prefix=OUTSIDE

// A force or release cannot name a part of a variable, also not through a
// modport expression, and only bits that exist of a net (IEEE 1800-2023
// 10.6.2, 11.5.1).
interface Bus;
  logic [7:0] c, d;
  modport drv(output .p({c, d}));
endinterface

module Drive(Bus.drv x);
`ifdef FORCE
  // FORCE: force-part-error.sv":[[#@LINE+1]]:{{[0-9]+}}): error: force cannot name a part of a variable or of a modport expression{{$}}
  initial force x.p[7:4] = 4'hf;
`endif
`ifdef RELEASE
  // RELEASE: force-part-error.sv":[[#@LINE+1]]:{{[0-9]+}}): error: release cannot name a part of a variable or of a modport expression{{$}}
  initial release x.p[7:4];
`endif
endmodule

module top;
  Bus i();
  Drive drive(i);
  wire [7:0] n;
`ifdef OUTSIDE
  // OUTSIDE: force-part-error.sv":[[#@LINE+1]]:{{[0-9]+}}): error: force and release cannot select bits outside of the net{{$}}
  initial force n[9:6] = 4'b0101;
`endif
endmodule
