// CLAUSE: add_state_transition
// REQUIRES: upf
// SINCE: 0.3.0
// IEEE 1801-2018 4.7.3 and 4.7.4 (upf.txt:2731-2736,2801-2804) require
// disjoint fundamental states. The explicit ON definition uses a third
// voltage beyond the range of this test.
// IEEE 1801-2018 6.7 (upf.txt:5552-5554,5591-5594) checks the named
// illegal DOWN transition while UP remains legal.
// RUN: %talos --std=1800-2023 --compile-threads=1 --top=top --upf %S/Inputs/6.7/design.upf -O3 --execution-tier=%tier %s -o %t.exe
// RUN: %not %t.exe
// CHECK-NOT: illegal power state transition
// CHECK: LO q=1
// CHECK-NEXT: up q=1
// CHECK-NEXT: UPF supply set /top/CORE: illegal power state transition DOWN
// CHECK-NEXT: down q=1
// CHECK-NOT: illegal power state transition

module leaf(output wire q);
  assign q = 1;
endmodule
module top;
  import UPF::*;
  localparam int STDERR = 32'h8000_0002;
  wire q;
  leaf dut(q);
  initial begin
    void'(supply_on("/top/VSS", 0.0));
    void'(supply_on("/top/VDD", 0.8));
    #1 $fdisplay(STDERR, "LO q=%b", q);
    void'(supply_on("/top/VDD", 1.0));
    #1 $fdisplay(STDERR, "up q=%b", q);
    void'(supply_on("/top/VDD", 0.8));
    #1 $fdisplay(STDERR, "down q=%b", q);
    $finish;
  end
endmodule
