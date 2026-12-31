// RUN: talos -emit-sim %s -o - | FileCheck %s

// A specify path (IEEE 1800-2023 30.4) whose destination has several
// continuous drivers needs one registration per source, shared by all
// eight drivers in declaration order.

module path_cell(input logic d, e, output wire struct packed {logic a, b, c, f, g, h, i, j;} q);
  and g0(q.a, d, e);
  or g1(q.b, d, e);
  and g2(q.c, d, e);
  or g3(q.f, d, e);
  and g4(q.g, d, e);
  or g5(q.h, d, e);
  and g6(q.i, d, e);
  or g7(q.j, d, e);
  specify (d *> q) = 3; (e *> q) = 4; endspecify
endmodule

module top;
  logic d = 0, e = 1;
  wire struct packed {logic a, b, c, f, g, h, i, j;} q;
  path_cell u(d, e, q);
  initial begin
    #10 $display("q=%b", q);
    d = 1;
    #10 $display("q=%b", q);
  end
endmodule

// CHECK-NOT: $timing_path_snapshot
// CHECK: simulation.timing_path.procedural.register
// CHECK-SAME: drivers({{(%[a-zA-Z0-9_]+, ){7}%[a-zA-Z0-9_]+}} :
// CHECK: simulation.timing_path.procedural.register
// CHECK-NOT: simulation.timing_path.procedural.register
