// RUN: talos -O0 %s -o %t
// RUN: %t | FileCheck %s

module path_cell(input logic d, e, output wire struct packed {bit a; logic b;} q);
  and g(q.a, d, e);
  and h(q.b, d, e);
  specify (d *> q) = 3; (e *> q) = 4; endspecify
endmodule

module top;
  logic d = 0, e = 1, delayed = 1;
  wire struct packed {bit a; logic b;} delayed_q, path_q;
  assign #5 delayed_q.a = delayed;
  assign delayed_q.b = 1'b1;
  path_cell u(d, e, path_q);
  initial begin
    #1 $display("initial %b", delayed_q);
    #5 $display("settled %b %b", delayed_q, path_q);
    d = 1;
    delayed = 0;
    #2 delayed = 1;
    #2 $display("path %b %b", delayed_q, path_q);
    #2 $display("pulse %b", delayed_q);
    delayed = 0;
    #6 $display("fall %b", delayed_q);
  end
endmodule
// CHECK: initial x1
// CHECK-NEXT: settled 11 00
// CHECK-NEXT: path 11 11
// CHECK-NEXT: pulse 11
// CHECK-NEXT: fall 01
