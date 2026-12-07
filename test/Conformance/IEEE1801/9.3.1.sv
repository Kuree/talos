// CLAUSE: Supply state and power state control
// REQUIRES: upf
// SINCE: 0.3.0
// Pins: choosing a CORRUPT state can corrupt the domain while its primary
// power and ground stay FULL_ON. supply_off independently corrupts the domain.
// IEEE 1801-2018 9.3.1 (upf.txt:14226-14230,14250-14268) applies explicit
// supply-state terms. ON and RET are disjoint as required by upf.txt:2731-2736.
// Section 9.3.1 (upf.txt:14247-14248) describes supply_off preserving
// voltage. Section 11.2.3.3.5 (upf.txt:21060-21061) sets it to zero.
// Talos follows the function-specific definition.
// RUN: %talos --std=1800-2023 --compile-threads=1 --top=top --upf %S/Inputs/9.3.1/design.upf -O3 --execution-tier=%tier %s -o %t.exe
// RUN: %t.exe
// CHECK: on q=1 power=FULL_ON voltage=1000000 ground=FULL_ON bias=FULL_ON
// CHECK-NEXT: RET q=x power=FULL_ON voltage=1000000 ground=FULL_ON bias=OFF
// CHECK-NEXT: ON q=1 power=FULL_ON voltage=1000000 ground=FULL_ON bias=FULL_ON
// CHECK-NEXT: off q=x power=OFF voltage=0 ground=FULL_ON bias=FULL_ON

module leaf(output wire q);
  assign q = 1;
endmodule
module top;
  import UPF::*;
  wire q;
  leaf dut(q);
  task automatic show(string label);
    upfSupplyTypeT power = get_supply_value("/top/VDD");
    upfSupplyTypeT ground = get_supply_value("/top/VSS");
    upfSupplyTypeT bias = get_supply_value("/top/VBIAS");
    $display("%s q=%b power=%s voltage=%0d ground=%s bias=%s", label, q,
             power.state.name(), power.voltage, ground.state.name(),
             bias.state.name());
  endtask
  initial begin
    void'(supply_on("/top/VDD", 1.0));
    void'(supply_on("/top/VSS", 0.0));
    void'(supply_on("/top/VBIAS", 0.9));
    #1 show("on");
    if (!set_power_state("/top/CORE", "RET")) $fatal(1, "RET");
    #1 show("RET");
    if (!set_power_state("/top/CORE", "ON")) $fatal(1, "ON");
    #1 show("ON");
    void'(supply_off("/top/VDD"));
    #1 show("off");
    $finish;
  end
endmodule
