// RUN: %split-file %s %t
// RUN: cd %t && talos -emit-slang design.sv -o - | FileCheck %s --check-prefix=IR
// RUN: cd %t && talos -O3 design.sv -o sim && ./sim +SDF=cells.sdf 2>&1 | FileCheck %s --check-prefix=CELLS
// RUN: cd %t && not ./sim +SDF=port.sdf 2>&1 | FileCheck %s --check-prefix=PORT
// RUN: cd %t && not ./sim +SDF=wire.sdf 2>&1 | FileCheck %s --check-prefix=WIRE

// The compiler does not know the name of this file. The ports keep their nets,
// and the module paths take new delays, limits and specparams (32.9). A delay of
// a port stops the simulation.
// IR-NOT: sdf_interconnect
// CELLS-NOT: error
// CELLS: 23 y=1
// CELLS-NEXT: 26 z=1
// CELLS-NEXT: 28 p=x
// CELLS-NEXT: 32 p=0
// CELLS-NEXT: done
// PORT: error: port.sdf:3:{{[0-9]+}}: SDF file "port.sdf" delays port 'top.u.a', but the file could not be read when the design was compiled
// PORT-NOT: done
// WIRE: error: wire.sdf:3:{{[0-9]+}}: SDF file "wire.sdf" delays port 'top.v.a', but the file could not be read when the design was compiled
// WIRE-NOT: done

//--- design.sv
`timescale 1ns/1ns
module cell_(input wire a, g, output wire y);
  assign y = a;
  specify if (g) (a => y) = 1; endspecify
endmodule
module labelled(input wire a, output wire y);
  specparam cap = 2;
  assign y = a;
  specify (a => y) = cap; endspecify
endmodule
module pulse(input wire a, output wire y);
  assign y = a;
  specify (a => y) = 8; endspecify
endmodule
module top;
  logic a = 0, b = 0;
  wire y, z, p;
  string file;
  cell_ u(a, 1'b1, y);
  labelled v(y, z);
  pulse w(b, p);
  always @(y) if ($time >= 20) $display("%0d y=%b", $time, y);
  always @(z) if ($time >= 20) $display("%0d z=%b", $time, z);
  always @(p) if ($time >= 20) $display("%0d p=%b", $time, p);
  initial begin
    if (!$value$plusargs("SDF=%s", file)) $fatal(1, "no file");
    #4 $sdf_annotate(file);
    #16 a = 1; b = 1;
    #4 b = 0;
    #20 $display("done");
  end
endmodule

//--- cells.sdf
(DELAYFILE (SDFVERSION "4.0") (DIVIDER /) (TIMESCALE 1ns)
  (CELL (CELLTYPE "cell_") (INSTANCE u)
    (DELAY (ABSOLUTE (COND g (IOPATH a y (3))))))
  (CELL (CELLTYPE "labelled") (INSTANCE v) (LABEL (ABSOLUTE (cap 3))))
  (CELL (CELLTYPE "pulse") (INSTANCE w) (DELAY (PATHPULSE (1) (5)))))

//--- port.sdf
(DELAYFILE (SDFVERSION "4.0") (DIVIDER /) (TIMESCALE 1ns)
  (CELL (CELLTYPE "top") (INSTANCE)
    (DELAY (ABSOLUTE (PORT u/a (3))))))

//--- wire.sdf
(DELAYFILE (SDFVERSION "4.0") (DIVIDER /) (TIMESCALE 1ns)
  (CELL (CELLTYPE "top") (INSTANCE)
    (DELAY (ABSOLUTE (INTERCONNECT u/y v/a (3))))))
