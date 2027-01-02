// RUN: talos -emit-talos %s -o /dev/null 2>&1 | FileCheck %s --check-prefix=WARN
// RUN: not talos -DERRORS -emit-talos %s -o /dev/null 2>&1 | FileCheck %s --check-prefix=ERROR

// A doubtful declaration of a module path gets one line, without the source text
// and without a second position. Other diagnostics keep both.
// WARN: specify-path-diagnostics.sv:[[@LINE+10]]:{{[0-9]+}}: warning: duplicate timing path [-Wdup-timing-path]
// WARN-NOT: {{.}}
// ERROR: specify-path-diagnostics.sv:[[@LINE+10]]:{{[0-9]+}}: error: declare pulsestyle_ondetect before the module path to 'y' [-Winvalid-pulsestyle]
// ERROR-NEXT: specify-path-diagnostics.sv:[[@LINE+15]]:{{[0-9]+}}: error: use of undeclared identifier 'missing'
// ERROR-NEXT: assign z = missing;
`timescale 1ns/1ns
module top(input wire a, g, input wire [3:0] d, output logic [3:0] y);
  always @(posedge a) y = d;
  specify
    if (g) (posedge a *> (y : d)) = 6;
    if (g && a) (posedge a *> (y[1:0] : d[1:0])) = 3;
`ifdef ERRORS
    pulsestyle_ondetect y;
`endif
  endspecify
endmodule
`ifdef ERRORS
module other(output wire z);
  assign z = missing;
endmodule
`endif
