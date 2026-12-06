// RUN: %split-file %s %t
// RUN: cd %t && talos --execution-tier=native design.sv -o %t.exe
// RUN: %t.exe | FileCheck %s

// IEEE 1497-2001 3.2.5, 3.2.7 and 3.2.8 distinguish escaped characters
// inside identifiers from hierarchy dividers and unescaped bit indices.
// IEEE 1800-2023 5.6.1 defines the SV spellings (lrm-2023.txt:4140–4148).
// CHECK: deep=13 bracket=14 indexed=15 sibling=11 port=15

//--- design.sv
`timescale 1ns/1ns
module leaf(input wire a, output wire z);
  assign z = a;
  specify
    (a => z) = (1, 1);
  endspecify
endmodule

module branch(input wire a, output wire z);
  leaf \x/y (a, z);
endmodule

module collector(input wire i, output wire z);
  assign z = i;
endmodule

module top;
  bit a;
  wire deep_z, bracket_z, sink_z;
  wire [1:0] indexed_z;
  branch sub(a, deep_z);
  leaf \a[b (a, bracket_z);
  leaf indexed[1:0](a, indexed_z);
  collector \sink/leaf (deep_z, sink_z);

  int deep_at, bracket_at, indexed_at, sibling_at, sink_at;
  always @(posedge deep_z) deep_at = int'($time);
  always @(posedge bracket_z) bracket_at = int'($time);
  always @(posedge indexed_z[1]) indexed_at = int'($time);
  always @(posedge indexed_z[0]) sibling_at = int'($time);
  always @(posedge sink_z) sink_at = int'($time);

  initial begin
    $sdf_annotate("paths.sdf");
    #10 a = 1;
    #7 $display("deep=%0d bracket=%0d indexed=%0d sibling=%0d port=%0d",
                deep_at, bracket_at, indexed_at, sibling_at, sink_at);
    $finish;
  end
endmodule

//--- paths.sdf
(DELAYFILE
  (SDFVERSION "3.0")
  (DIVIDER /)
  (TIMESCALE 1ns)
  (CELL (CELLTYPE "leaf") (INSTANCE sub/x\/y)
    (DELAY (ABSOLUTE (IOPATH a z (3) (3)))))
  (CELL (CELLTYPE "leaf") (INSTANCE a\[b)
    (DELAY (ABSOLUTE (IOPATH a z (4) (4)))))
  (CELL (CELLTYPE "leaf") (INSTANCE indexed[1])
    (DELAY (ABSOLUTE (IOPATH a z (5) (5)))))
  (CELL (CELLTYPE "top") (INSTANCE)
    (DELAY (ABSOLUTE (INTERCONNECT sub/x\/y/z sink\/leaf/i (2))))))
