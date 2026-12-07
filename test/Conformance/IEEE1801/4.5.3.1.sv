// CLAUSE: HDL supply ports and nets
// REQUIRES: upf
// SINCE: 0.3.0
// Pins: UPF and HDL read the same implemented supply object.
// IEEE 1801-2018 4.5.3.1 and 8.3.4 (upf.txt:1846-1855,13961-13970).
// RUN: %talos --std=1800-2023 --compile-threads=1 --top=top --upf %S/Inputs/4.5.3.1/design.upf -O3 --execution-tier=%tier %s -o %t.exe
// RUN: %t.exe
// CHECK-DAG: {{^PASS$}}

module top;
  import UPF::*;
  supply_net_type rail;
  upfSupplyTypeT sampled;
  initial begin
    if (!supply_on("/top/rail", 1.0)) $fatal(1, "HDL-defined supply");
    sampled = get_supply_value("/top/rail");
    if (sampled.state != FULL_ON || sampled.voltage != 1000000 ||
        rail.state != sampled.state || rail.voltage != sampled.voltage)
      $fatal(1, "HDL and UPF values differ");
    $display("PASS");
    $finish;
  end
endmodule
