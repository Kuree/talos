// CLAUSE: set_power_state
// REQUIRES: upf
// SINCE: 0.3.0
// IEEE 1801-2018 9.3.1 and 11.2.3.3.9 (upf.txt:14250-14270,21375-21391):
// a deferred NORMAL state drives its supply functions and makes the leaf
// visible. The separate ON predicate is disjoint at the test voltage.
// RUN: %talos --std=1800-2023 --compile-threads=1 --top=top --upf %S/Inputs/11.2.3.3.9/design.upf -O3 --execution-tier=%tier %s -o %t.exe
// RUN: %t.exe
// CHECK: {{^before=x$}}
// CHECK-NEXT: {{^activated=1 power=1 ground=1$}}

module leaf(output wire value);
  assign value = 1'b1;
endmodule
module top;
  import UPF::*;
  wire value;
  leaf dut(value);
  initial begin
    void'(supply_on("/top/VDD", 0.85));
    void'(supply_on("/top/VSS", 0.0));
    #1 $display("before=%b", value);
    if (!set_power_state("/top/CORE", "RET")) $fatal(1, "deferred state");
    #1 $display("activated=%b power=%0d ground=%0d", value,
                get_supply_state(get_supply_value("/top/VDD")),
                get_supply_state(get_supply_value("/top/VSS")));
    $finish;
  end
endmodule
