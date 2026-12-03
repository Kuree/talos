// RUN: talos --std=1800-2023 --top=top --vpi=read -O0 -emit-sim --mlir-print-debuginfo %S/Inputs/compilation-unit-other.sv %s -o %t.separate.mlir
// RUN: env TALOS_TEST_INPUT=%t.separate.mlir %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.SeparateCompilationUnits
// RUN: talos --std=1800-2023 --top=top --single-unit -DJOIN_UNITS --vpi=full -O3 -emit-sim --mlir-print-debuginfo %S/Inputs/compilation-unit-other.sv %s -o %t.joined.mlir
// RUN: env TALOS_TEST_INPUT=%t.joined.mlir %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.JoinedCompilationUnit
// RUN: talos --std=1800-2023 --top=top --vpi=full -O3 --execution-tier=bytecode %S/Inputs/compilation-unit-other.sv %s -o %t.bytecode
// RUN: %t.bytecode
// RUN: talos --std=1800-2023 --top=top --vpi=full -O3 --execution-tier=native %S/Inputs/compilation-unit-other.sv %s -o %t.native
// RUN: %t.native

import p::*;
`include "Inputs/compilation-unit-header.svh"

int same;
int items[2];
event unit_pulse;
event unit_events[-1:0][6:5];
wire [1:0] unit_net;
wire [1:0] unit_array[2:1];
nettype p::net_payload UnitNetType;
UnitNetType atomic_net;
UnitNetType outer_array[1:0];
interconnect unit_inferred;
interconnect unit_interconnect[1:0];
parameter int WHICH = 11;
parameter type UnitType = int;
typedef enum int {HERE = 1} Word;
class LocalClass;
  int property_value;
  class Nested;
  endclass
endclass
task local_task(); endtask
function int local_fn(input int base, output int observed);
  static int count = 1;
  observed = count++;
  return base + observed;
endfunction

module net_receiver(input wire [1:0] pin);
endmodule

module net_driver(output wire logic pin);
  assign pin = 1'b1;
endmodule

interface memory_if;
  int items[2];
endinterface

program memory_prog;
  int items[2];
endprogram

module top #(parameter type ModuleType = shortint);
  wire [1:0] readback;
  UnitType unit_typed;
  ModuleType module_typed;
  p::PackageType package_typed;
  int scalar_pulses = 0;
  int array_pulses = 0;
  int sibling_pulses = 0;
  always @($unit::unit_pulse) scalar_pulses++;
  always @($unit::unit_events[-1][6]) array_pulses++;
  always @($unit::unit_events[-1][5]) sibling_pulses++;
  assign unit_net = 2'b01;
  second_scope other(readback);
  net_receiver receiver(.pin(unit_net));
  net_driver inferred(unit_inferred);
  net_driver upper(unit_interconnect[1]);
  net_driver lower(unit_interconnect[0]);
  net_driver package_driver(p::package_inferred);
  memory_if memory_interface();
  memory_prog memory_program();
  initial begin
    int observed;
    if ($unit::local_fn(10, observed) != 11 || observed != 1) $fatal;
    if (other.call_unit_fn(200, observed) != 220 || observed != 20) $fatal;
    if ($unit::local_fn(10, observed) != 12 || observed != 2) $fatal;
    if (other.call_unit_fn(200, observed) != 221 || observed != 21) $fatal;
    ->> $unit::unit_pulse;
    #1;
    if (receiver.pin !== 2'b01 || readback !== 2'b10) $fatal;
    if (scalar_pulses != 1 || array_pulses != 0 || sibling_pulses != 0) $fatal;
    ->> $unit::unit_events[-1][6];
    #1;
    if (scalar_pulses != 1 || array_pulses != 1 || sibling_pulses != 0) $fatal;
`ifndef JOIN_UNITS
    if (other.scalar_pulses != 0 || other.array_pulses != 0) $fatal;
`endif
    $finish;
  end
endmodule
