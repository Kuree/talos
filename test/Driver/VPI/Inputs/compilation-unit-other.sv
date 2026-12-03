package p;
  int same;
  int imported;
  int package_items[2];
  wire package_net;
  interconnect package_inferred;
  parameter type PackageType = byte;
  typedef logic [1:0] net_payload[2:1];
  class LocalClass;
  endclass
endpackage

package empty_memory;
  int scalar;
endpackage

`ifdef JOIN_UNITS
  int other;
  wire [1:0] other_net;
  function int other_fn(input int base, output int observed);
    static int count = 20;
    observed = count++;
    return base + observed;
  endfunction
`else
  int same;
  int items[4:2];
  event unit_pulse;
  event unit_events[-1:0][6:5];
  wire [1:0] unit_net;
  parameter int WHICH = 22;
  parameter type UnitType = bit;
  typedef enum int {THERE = 2} Word;
  nettype p::net_payload UnitNetType;
  class OtherClass;
  endclass
  task local_task(); endtask
  function int local_fn(input int base, output int observed);
    static int count = 20;
    observed = count++;
    return base + observed;
  endfunction
`endif

module second_scope(output wire [1:0] readback);
`ifndef JOIN_UNITS
  UnitType unit_typed;
`endif
`ifdef JOIN_UNITS
  assign other_net = 2'b10;
  assign readback = other_net;
`else
  int scalar_pulses = 0;
  int array_pulses = 0;
  always @($unit::unit_pulse) scalar_pulses++;
  always @($unit::unit_events[-1][6]) array_pulses++;
  assign unit_net = 2'b10;
  assign readback = unit_net;
`endif
  function int call_unit_fn(input int base, output int observed);
`ifdef JOIN_UNITS
    return $unit::other_fn(base, observed);
`else
    return $unit::local_fn(base, observed);
`endif
  endfunction
endmodule
