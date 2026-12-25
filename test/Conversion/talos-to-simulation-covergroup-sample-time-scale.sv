// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 3.14.2.2, 19.3, 21.3.3: a coverpoint can call $sformatf. Its
// time unit is that of the scope that declares the covergroup, and not that of
// the unit that creates or samples it, whose own calls keep theirs. That holds
// also for its bins and for a default argument (13.5.3), but not for an argument
// that the caller gives.
package shared;
  timeunit 1ns / 1ps;
  bit clk;
  covergroup clocked @(posedge clk);
    coverpoint ($sformatf("%0t", 2) == "2000ps");
  endgroup
  covergroup called;
    coverpoint ($sformatf("%0t", 3) == "3000ps");
  endgroup
  covergroup defaults(bit c = ($sformatf("%0t", 5) == "5000ps"))
      with function sample(bit s = ($sformatf("%0t", 6) == "6000ps"));
    coverpoint s {bins hit = {c && $sformatf("%0t", 7) == "7000ps"};}
  endgroup
endpackage

module top;
  timeunit 1ps / 1ps;
  shared::clocked at_event = new;
  shared::called at_call = new;
  string text;
  initial begin
    shared::defaults omitted, given;
    at_call.sample();
    text = $sformatf("%0t", 4);
    omitted = new;
    omitted.sample();
    given = new($sformatf("%0t", 8) == "8ps");
    given.sample($sformatf("%0t", 9) == "9ps");
  end
endmodule

// CHECK: simulation.string.output_format {{.*}}scope = "shared::clocked", time_multiplier = 1000 : i64
// CHECK: simulation.string.output_format {{.*}}scope = "shared::called", time_multiplier = 1000 : i64
// CHECK: simulation.string.output_format {{.*}}scope = "top", time_multiplier = 1 : i64
// CHECK: %[[C:.*]] = arith.constant {{.*}}5 : i32
// CHECK: simulation.string.output_format {{.*}}, %[[C]]) {{.*}}time_multiplier = 1000 : i64
// CHECK: %[[B:.*]] = arith.constant {{.*}}7 : i32
// CHECK: simulation.string.output_format {{.*}}, %[[B]]) {{.*}}time_multiplier = 1000 : i64
// CHECK: %[[S:.*]] = arith.constant {{.*}}6 : i32
// CHECK: simulation.string.output_format {{.*}}, %[[S]]) {{.*}}time_multiplier = 1000 : i64
// CHECK: %[[C2:.*]] = arith.constant {{.*}}8 : i32
// CHECK: simulation.string.output_format {{.*}}, %[[C2]]) {{.*}}time_multiplier = 1 : i64
// CHECK: %[[B2:.*]] = arith.constant {{.*}}7 : i32
// CHECK: simulation.string.output_format {{.*}}, %[[B2]]) {{.*}}time_multiplier = 1000 : i64
// CHECK: %[[S2:.*]] = arith.constant {{.*}}9 : i32
// CHECK: simulation.string.output_format {{.*}}, %[[S2]]) {{.*}}time_multiplier = 1 : i64
