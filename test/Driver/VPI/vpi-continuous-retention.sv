// REQUIRES: native-elf
// RUN: %target_clang -fPIC -shared -nostdlib %S/Inputs/continuous-retention.c -I%resource_dir/include -o %t.so
// RUN: talos -O3 --upf %S/Inputs/continuous-retention.upf --vpi=full %s %t.so -o %t
// RUN: %t | FileCheck %s --match-full-lines

module leaf(input logic clk, input logic [7:0] d, output logic [7:0] q = 0);
  always @(posedge clk) q = d;
endmodule

module top;
  import UPF::*;
  bit clk, restore, a;
  logic save;
  wire qualify, other;
  assign other = 0;
  assign #2 {save, qualify} = {a, !a};
  logic [7:0] d;
  wire [7:0] q;
  leaf dut(clk, d, q);
  task automatic tick(input logic [7:0] data);
    d = data; #1 clk = 1; #1 clk = 0;
  endtask
  initial begin
    if (!supply_on("/top/CORE.power") || !supply_on("/top/CORE.ground", 0.0))
      $fatal;
    #3 tick(8'h11);
    a = 1;
    #3 tick(8'h22);
    a = 0;
    tick(8'h33);
    #1 tick(8'h44);
    restore = 1; #1 restore = 0;
    #1 $display("other=%b restored=%h", other, q);
  end
endmodule
// CHECK: put error=0
// CHECK-NEXT: other=1 restored=33
