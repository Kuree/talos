// CLAUSE: set_supply_state
// REQUIRES: upf
// SINCE: 0.3.0
// IEEE 1801-2018 9.3.1 and 11.2.3.3.7 (upf.txt:14226-14230,21243-21259):
// a direct state assignment preserves the existing voltage.
// RUN: %talos --std=1800-2023 --compile-threads=1 --top=top --upf %S/Inputs/11.2.3.3.7/design.upf -O3 --execution-tier=%tier %s -o %t.exe
// RUN: %t.exe
// CHECK-DAG: {{^PASS$}}

module top;
  import UPF::*;
  upfSupplyTypeT value;
  initial begin
    if (!supply_on("/top/VDD", 0.85)) $fatal(1, "initial voltage");
    #1;
    if (!set_supply_state("/top/VDD", PARTIAL_ON)) $fatal(1, "set state");
    value = get_supply_value("/top/VDD");
    if (get_supply_state(value) != PARTIAL_ON || value.voltage != 850000)
      $fatal(1, "state or preserved voltage");
    $display("PASS");
    $finish;
  end
endmodule
