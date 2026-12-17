// RUN: talos -emit-sim %s -o - | FileCheck %s

// A specify path (IEEE 1800-2023 30.4) whose destination has several
// continuous drivers keeps per-driver source snapshots. They are numbered in
// driver order, so a design always compiles to the same state layout.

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

// CHECK: hierarchy "top.u.q.$timing_path_snapshot_34_0"
// CHECK: hierarchy "top.u.q.$timing_path_snapshot_34_1"
// CHECK: hierarchy "top.u.q.$timing_path_snapshot_41_0"
// CHECK: hierarchy "top.u.q.$timing_path_snapshot_41_1"
// CHECK: hierarchy "top.u.q.$timing_path_snapshot_48_0"
// CHECK: hierarchy "top.u.q.$timing_path_snapshot_48_1"
// CHECK: hierarchy "top.u.q.$timing_path_snapshot_55_0"
// CHECK: hierarchy "top.u.q.$timing_path_snapshot_55_1"
// CHECK: hierarchy "top.u.q.$timing_path_snapshot_62_0"
// CHECK: hierarchy "top.u.q.$timing_path_snapshot_62_1"
// CHECK: hierarchy "top.u.q.$timing_path_snapshot_69_0"
// CHECK: hierarchy "top.u.q.$timing_path_snapshot_69_1"
// CHECK: hierarchy "top.u.q.$timing_path_snapshot_76_0"
// CHECK: hierarchy "top.u.q.$timing_path_snapshot_76_1"
// CHECK: hierarchy "top.u.q.$timing_path_snapshot_83_0"
// CHECK: hierarchy "top.u.q.$timing_path_snapshot_83_1"
