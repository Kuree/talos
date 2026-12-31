// RUN: talos -O0 %s -o %t.native-o0
// RUN: %t.native-o0 | FileCheck %s
// RUN: talos -O3 %s -o %t.native-o3
// RUN: %t.native-o3 | FileCheck %s
// RUN: talos -O0 --execution-tier=bytecode %s -o %t.bytecode-o0
// RUN: %t.bytecode-o0 | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bytecode-o3
// RUN: %t.bytecode-o3 | FileCheck %s

`timescale 1ns / 1ns

module strength_edge_cell(input wire data, input wire enable,
                          output wire destination);
  bufif1 (strong1, pull0) gate(destination, data, enable);
  specify
    (posedge data => (destination +: data)) =
        (1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12);
  endspecify
endmodule

module specify_strength_pair_edge_runtime;
  logic data = 0;
  logic enable = 1'bx;
  wire destination;
  strength_edge_cell dut(data, enable, destination);

  initial begin
    #13;
    $display("initial=%v", destination);
    data = 1;
    #0;
    $display("strength-change=%v", destination);
    enable = 0;
    #0;
    $display("release-now=%v", destination);
    #10 $display("release-pending=%v", destination);
    #2 $display("release-later=%v", destination);
    $finish;
  end
endmodule

// The change from L to H retains X and changes strength immediately.
// X to Z uses the latest posedge and delay 11 (28.12.2, 30.5.1, 30.5.3).
// CHECK: initial=PuL
// CHECK-NEXT: strength-change=StH
// CHECK-NEXT: release-now=StH
// CHECK-NEXT: release-pending=StH
// CHECK-NEXT: release-later=HiZ
