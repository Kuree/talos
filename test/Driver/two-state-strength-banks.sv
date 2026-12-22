// RUN: talos --two-state %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 28.6, 28.16 and 30.5.1. A disabled gate releases
// its contribution. A pull-up makes a released low bank observable. Before its
// first update a delayed gate drives x, which a two-state run reads as 0.
module path_gate(input wire d, en, output wire y);
  bufif1 (y, d, en);
  specify
    (d => y) = (2, 3, 5);
    (en => y) = (2, 3, 7);
  endspecify
endmodule

module top;
  bit data, enable = 1;
  tri1 direct_out, delayed_out, path_out;
  bufif1 direct(direct_out, data, enable);
  nmos #(2, 3, 5) delayed(delayed_out, data, enable);
  path_gate p(data, enable, path_out);
  initial begin
    #1 $display("initial %b%b%b", direct_out, delayed_out, path_out);
    #4 $display("low %b%b%b", direct_out, delayed_out, path_out);
    data = 1;
    #4 $display("high %b%b%b", direct_out, delayed_out, path_out);
    data = 0;
    #4 enable = 0;
    #1 $display("releasing %b%b%b", direct_out, delayed_out, path_out);
    #5 $display("gate off %b%b%b", direct_out, delayed_out, path_out);
    #2 $display("off %b%b%b", direct_out, delayed_out, path_out);
  end
endmodule
// CHECK: initial 001
// CHECK-NEXT: low 000
// CHECK-NEXT: high 111
// CHECK-NEXT: releasing 100
// CHECK-NEXT: gate off 110
// CHECK-NEXT: off 111
