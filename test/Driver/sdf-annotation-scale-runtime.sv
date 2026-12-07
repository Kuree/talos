// RUN: %split-file %s %t
// RUN: cd %t && talos --execution-tier=native design.sv -o %t.exe
// RUN: %t.exe | FileCheck %s

// IEEE 1800-2023 32.9 (lrm-2023.txt:61531–61538,61555–61565).
// With 1 ns precision, scaling 1.5 by 1.6 gives a two-tick delay.
// Rounding to two before scaling would give three ticks.
// CHECK: rounded=12 minimum=12 typical=13 mtm=14 plain=13

//--- design.sv
`timescale 1ns/1ns
module delay_cell(input wire a, output wire y);
  assign y = a;
  specify
    (a => y) = (1, 1);
  endspecify
endmodule

module top;
  bit a;
  wire r, n, t, b, p;
  delay_cell rounded(a, r), from_min(a, n), from_typ(a, t), per_corner(a, b), plain(a, p);
  int r_at, n_at, t_at, b_at, p_at;
  always @(posedge r) r_at = int'($time);
  always @(posedge n) n_at = int'($time);
  always @(posedge t) t_at = int'($time);
  always @(posedge b) b_at = int'($time);
  always @(posedge p) p_at = int'($time);
  initial begin
    $sdf_annotate("timing.sdf", rounded, , , "MINIMUM", "1.6:1.4:1.2");
    $sdf_annotate("timing.sdf", from_min, , , "MAXIMUM", "1.6:1.4:1.2", "FROM_MINIMUM");
    $sdf_annotate("timing.sdf", from_typ, , , "MAXIMUM", "1.6:1.4:1.2", "FROM_TYPICAL");
    $sdf_annotate("timing.sdf", per_corner, , , "TYPICAL", "1.6:1.4:1.2", "FROM_MTM");
    $sdf_annotate("timing.sdf", plain, , , "TYPICAL");
    #10 a = 1;
    #6 $display("rounded=%0d minimum=%0d typical=%0d mtm=%0d plain=%0d",
                r_at, n_at, t_at, b_at, p_at);
    $finish;
  end
endmodule

//--- timing.sdf
(DELAYFILE
  (SDFVERSION "3.0")
  (TIMESCALE 1ns)
  (CELL (CELLTYPE "delay_cell") (INSTANCE)
    (DELAY (ABSOLUTE (IOPATH a y (1.5:2.5:3.5) (1.5:2.5:3.5))))))
