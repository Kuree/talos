// RUN: talos -emit-talos --std=1800-2017 %s | FileCheck %s --check-prefix=IEEE2017
// RUN: talos -emit-talos --std=1800-2023 %s | FileCheck %s --check-prefix=IEEE2023

// A time literal is a realtime value scaled to the current time unit.
// Unlike IEEE 1800-2017 5.8 (round half away from zero), IEEE 1800-2023 5.8
// does not round time literals to the current time precision, so a literal
// finer than the precision keeps its exact value outside a delay.
module top;
  timeunit 10ns/1ns;
  realtime finer = 2.1ns;
  realtime half = 0.5ns;
endmodule

// IEEE2017: talos.sv.expression.time_literal <{constant_value = "0.20000000000000001"
// IEEE2017: talos.sv.expression.time_literal <{constant_value = "0.10000000000000001"

// IEEE2023: talos.sv.expression.time_literal <{constant_value = "0.21000000000000002"
// IEEE2023: talos.sv.expression.time_literal <{constant_value = "0.050000000000000003"
