// CLAUSE: create_power_state_group
// REQUIRES: upf
// SINCE: 0.3.0
// IEEE 1801-2018 6.21 (upf.txt:7265-7272,7284-7289): the group reports
// its illegal joint state without changing the two domains' simstates.
// RUN: %talos --std=1800-2023 --compile-threads=1 --top=top --upf %S/Inputs/6.21/design.upf -O3 --execution-tier=%tier %s -o %t.exe
// RUN: %not %t.exe
// CHECK-NOT: illegal power state
// CHECK: A only 1x
// CHECK-NEXT: UPF power state group /top/G: illegal power state BOTH
// CHECK-NEXT: both 11
// CHECK-NEXT: A restored 1x
// CHECK-NOT: illegal power state

module leaf(output wire q);
  assign q = 1;
endmodule
module top;
  import UPF::*;
  localparam int STDERR = 32'h8000_0002;
  wire a, b;
  leaf dut(a), other(b);
  initial begin
    void'(supply_on("/top/A.power"));
    void'(supply_on("/top/A.ground", 0.0));
    void'(supply_on("/top/B.ground", 0.0));
    #1 $fdisplay(STDERR, "A only %b%b", a, b);
    void'(supply_on("/top/B.power"));
    #1 $fdisplay(STDERR, "both %b%b", a, b);
    void'(supply_off("/top/B.power"));
    #1 $fdisplay(STDERR, "A restored %b%b", a, b);
    $finish;
  end
endmodule
