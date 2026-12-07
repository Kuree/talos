// CLAUSE: Power state transitions
// REQUIRES: upf
// SINCE: 0.3.0
// IEEE 1801-2018 4.7.10 and 6.7 (upf.txt:3044-3062,5552-5558): the
// complete catalog accepts startup and UP and reports the unlisted down edge.
// The ON predicate uses a separate voltage to satisfy upf.txt:2731-2736.
// RUN: %talos --std=1800-2023 --compile-threads=1 --top=top --upf %S/Inputs/4.7.10/design.upf -O3 --execution-tier=%tier %s -o %t.exe
// RUN: %not %t.exe
// CHECK-NOT: illegal power state transition
// CHECK: LO q=1
// CHECK-NEXT: up q=1
// CHECK-NEXT: UPF supply set /top/CORE: illegal power state transition
// CHECK-SAME: outside the complete catalog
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
