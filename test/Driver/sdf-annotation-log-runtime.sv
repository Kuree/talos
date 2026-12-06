// RUN: %split-file %s %t
// RUN: cd %t && talos --execution-tier=native design.sv -o %t.exe
// RUN: mkdir -p %t/run
// RUN: cd %t/run && %t.exe | FileCheck %s --check-prefix=SIM
// RUN: FileCheck %s --check-prefix=LOG < %t/run/annotation.log

// The prebuilt executable writes the log from its own working directory
// (IEEE 1800-2023 32.9, lrm-2023.txt:61511–61512).
// SIM: first=13 second=14 load=15
// LOG: {{^}}first.sdf:{{[0-9]+}}:{{[0-9]+}} IOPATH top.first value[0]=3000000fs value[1]=3000000fs
// LOG-NEXT: {{^}}first.sdf:{{[0-9]+}}:{{[0-9]+}} skipped IOPATH top.first
// LOG-NEXT: {{^}}first.sdf:{{[0-9]+}}:{{[0-9]+}} TIMINGCHECK top.first value[2]=4000000fs value[3]=-2000000fs
// LOG-NEXT: {{^}}first.sdf:{{[0-9]+}}:{{[0-9]+}} skipped TIMINGCHECK top.first
// LOG-NEXT: {{^}}first.sdf:{{[0-9]+}}:{{[0-9]+}} INTERCONNECT top.load.i value[0]=2000000fs value[1]=2000000fs value[2]=2000000fs
// LOG-NEXT: {{^}}first.sdf:{{[0-9]+}}:{{[0-9]+}} skipped INTERCONNECT load.missing
// LOG-NEXT: {{^}}first.sdf:{{[0-9]+}}:{{[0-9]+}} skipped CELL missing
// LOG-NEXT: {{^}}second.sdf:{{[0-9]+}}:{{[0-9]+}} IOPATH top.second value[0]=4000000fs value[1]=4000000fs
// LOG-NOT: IOPATH

//--- design.sv
`timescale 1ns/1ns
module cell_leaf(input wire a, d, c, output wire y);
  logic notifier;
  assign y = a;
  specify
    (a => y) = (1, 1);
    $setuphold(posedge c, d, 1, 1, notifier);
  endspecify
endmodule

module sink(input wire i, output wire y);
  assign y = i;
endmodule

module top;
  bit a, d, c;
  wire first_y, second_y, load_y;
  cell_leaf first(a, d, c, first_y);
  cell_leaf second(a, d, c, second_y);
  sink load(first_y, load_y);
  int first_at, second_at, load_at;
  always @(posedge first_y) first_at = int'($time);
  always @(posedge second_y) second_at = int'($time);
  always @(posedge load_y) load_at = int'($time);
  initial begin
    $sdf_annotate("inputs/first.sdf", top, , "./annotation.log");
    $sdf_annotate("inputs/second.sdf", top, , "annotation.log");
    #10 a = 1;
    #6 $display("first=%0d second=%0d load=%0d", first_at, second_at, load_at);
    $finish;
  end
endmodule

//--- inputs/first.sdf
(DELAYFILE
  (SDFVERSION "3.0")
  (TIMESCALE 1ns)
  (CELL (CELLTYPE "cell_leaf") (INSTANCE first)
    (DELAY (ABSOLUTE (IOPATH a y (3) (3)) (IOPATH d y (7) (7))))
    (TIMINGCHECK (SETUPHOLD d (posedge c) (4) (-2))
                 (SETUPHOLD a (posedge c) (8) (-3))))
  (CELL (CELLTYPE "top") (INSTANCE)
    (DELAY (ABSOLUTE (INTERCONNECT first.y load.i (2))
                     (INTERCONNECT first.y load.missing (2)))))
  (CELL (CELLTYPE "cell_leaf") (INSTANCE missing)
    (DELAY (ABSOLUTE (IOPATH a y (5) (5))))))

//--- inputs/second.sdf
(DELAYFILE
  (SDFVERSION "3.0")
  (TIMESCALE 1ns)
  (CELL (CELLTYPE "cell_leaf") (INSTANCE second)
    (DELAY (ABSOLUTE (IOPATH a y (4) (4))))))
