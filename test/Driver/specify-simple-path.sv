// RUN: talos -O3 %s -o %t.native
// RUN: %t.native > %t.native.out
// RUN: FileCheck %s < %t.native.out
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | diff -u %t.native.out -
// RUN: talos -O0 -emit-sim %s -o %t.sim.mlir
// RUN: FileCheck %s --check-prefix=SIM < %t.sim.mlir

`timescale 1ns / 1ns

module rise_fall_path(input wire source, output wire destination);
  assign destination = source;
  specify
    specparam rise_delay = 1:2:3;
    specparam fall_delay = 2:3:4;
    (source => destination) = (rise_delay, fall_delay);
  endspecify
endmodule

module turnoff_path(input wire turnoff_enable, output wire destination);
  assign destination = turnoff_enable ? 1'bz : 1'b0;
  specify
    (turnoff_enable => destination) = (2, 3, 4);
  endspecify
endmodule

module specify_simple_path;
  logic source;
  logic turnoff_enable;
  wire delayed;
  wire delayed_z;

  rise_fall_path rise_fall(source, delayed);
  turnoff_path turnoff(turnoff_enable, delayed_z);

  initial begin
    source = 0;
    turnoff_enable = 0;
    #3;
    if (delayed !== 0 || delayed_z !== 0)
      $fatal(1, "initial path values were not delayed correctly");
    #1 source = 1;
    #1;
    if (delayed !== 0)
      $fatal(1, "rise path changed too early");
    #1;
    if (delayed !== 1)
      $fatal(1, "rise path did not use the rise delay");
    #1 source = 0;
    #2;
    if (delayed !== 1)
      $fatal(1, "fall path changed too early");
    #1;
    if (delayed !== 0)
      $fatal(1, "fall path did not use the fall delay");
    #1 turnoff_enable = 1;
    #3;
    if (delayed_z !== 0)
      $fatal(1, "turnoff path changed too early");
    #1;
    if (delayed_z !== 1'bz)
      $fatal(1, "turnoff path did not use the turnoff delay");
    #1 turnoff_enable = 0;
    #2;
    if (delayed_z !== 1'bz)
      $fatal(1, "fall from high impedance changed too early");
    #1;
    if (delayed_z !== 0)
      $fatal(1, "fall from high impedance did not use the fall delay");
    $display("PASSED");
    $finish;
  end
endmodule

// CHECK: PASSED
// SIM-COUNT-2: simulation.timing_path.procedural.register
// SIM: simulation.driver.drive_delayed_net
