// RUN: talos -emit-sim --two-state %s -o - | FileCheck %s

// IEEE 1800-2023 14.16: the driver a clocking output creates on a net is
// updated as if by a continuous assignment to the output expression, so it
// drives only the bits that expression selects. Outputs to different parts of
// one net must not drive each other's bits: in two-state there is no Z, so a
// whole-net driver would force the other part to zero.

typedef struct packed { logic v; logic d; } s_t;

module top;
  logic clk = 0;
  wire [1:0] o;
  wire s_t s;
  wire [3:0] w;
  clocking cb @(posedge clk);
    output ov = o[1];
    output od = o[0];
    output sv = s.v;
    output sd = s.d;
    output wc = {w[3], w[0]};
    output w2 = w[2];
  endclocking
  initial begin
    @(cb);
    cb.ov <= 1; cb.od <= 0; cb.sv <= 1; cb.sd <= 0; cb.wc <= 2'b10;
    cb.w2 <= 1;
  end
endmodule

// CHECK-DAG: simulation.driver.decl {{[0-9]+}} in {{[0-9]+}} drives [[O:[0-9]+]] : {{.*}} hierarchy "top.o" debug "clocking output" <{driven_low = 1 : i64, driven_width = 1 : i64}>
// CHECK-DAG: simulation.driver.decl {{[0-9]+}} in {{[0-9]+}} drives [[O]] : {{.*}} hierarchy "top.o" debug "clocking output" <{driven_low = 0 : i64, driven_width = 1 : i64}>
// CHECK-DAG: simulation.driver.decl {{[0-9]+}} in {{[0-9]+}} drives [[S:[0-9]+]] : {{.*}} hierarchy "top.s" debug "clocking output" <{driven_low = 1 : i64, driven_width = 1 : i64}>
// CHECK-DAG: simulation.driver.decl {{[0-9]+}} in {{[0-9]+}} drives [[S]] : {{.*}} hierarchy "top.s" debug "clocking output" <{driven_low = 0 : i64, driven_width = 1 : i64}>
// CHECK-DAG: simulation.driver.decl {{[0-9]+}} in {{[0-9]+}} drives [[W:[0-9]+]] : {{.*}} hierarchy "top.w" debug "clocking output" <{driven_low = 3 : i64, driven_width = 1 : i64}>
// CHECK-DAG: simulation.driver.decl {{[0-9]+}} in {{[0-9]+}} drives [[W]] : {{.*}} hierarchy "top.w" debug "clocking output" <{driven_low = 0 : i64, driven_width = 1 : i64}>
// CHECK-DAG: simulation.driver.decl {{[0-9]+}} in {{[0-9]+}} drives [[W]] : {{.*}} hierarchy "top.w" debug "clocking output" <{driven_low = 2 : i64, driven_width = 1 : i64}>
