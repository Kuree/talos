// CLAUSE: save_upf
// REQUIRES: upf
// SINCE: 0.3.0
// Pins: a fresh compile reloads the saved power intent and reproduces
// live and corrupt values (IEEE 1801-2018 6.39, upf.txt:9448-9453).
// RUN: env TALOS_SAVE_UPF_PROBE=%t.saved.upf %talos --std=1800-2023 --compile-threads=1 --top=top --upf %S/Inputs/6.39/design.upf -O3 --execution-tier=%tier %s -o %t.exe
// RUN: %t.exe
// RUN: %talos --std=1800-2023 --compile-threads=1 --top=top --upf %t.saved.upf -O3 --execution-tier=%tier %s -o %t.saved.exe
// RUN: %t.saved.exe
// CHECK: on dut=1 other=1
// CHECK: off dut=x other=1
// CHECK: on dut=1 other=1
// CHECK: off dut=x other=1

module leaf(output wire q);assign q=1;endmodule
module top;
import UPF::*;
wire a,b;leaf dut(a),other(b);
initial begin
void'(supply_on("/top/VDD"));void'(supply_on("/top/VSS",0.0));
#1;$display("on dut=%b other=%b",a,b);
void'(supply_off("/top/VDD"));#1;$display("off dut=%b other=%b",a,b);
$finish;
end
endmodule
