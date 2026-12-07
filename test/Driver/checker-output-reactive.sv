// RUN: talos --std=1800-2023 --vpi=off -O1 -fno-lto %s -o %t
// RUN: %t | FileCheck %s --match-full-lines

// IEEE 1800-2023 17.3 and 17.7.3 (lrm-2023.txt:33137–33139,
// 33180–33186, 33924–33929) drive actuals in Reactive. A #0 from a program
// runs in Re-Inactive, after Reactive updates and before Re-NBA.
checker output_check(input bit clk, input int data, output int value = 5,
                     output logic [31:0] status);
  always_ff @(posedge clk) value <= data;
  assert property (@(posedge clk) 1'b1) status = data + 100;
endchecker

program reactive_reader;
  initial begin
    @(posedge top.clk);
    #0 $display("reactive time=%0t value=%0d status=%0d active=%h",
                $time, top.flag, top.status, top.active_copy);
    #2;
  end
endprogram

module top;
  bit clk;
  int data = 17, flag, procedural_flag, active_flag, observed_input;
  logic [31:0] status, net_status, procedural_status;
  wire signed [31:0] net_flag;
  wire [31:0] active_copy;
  assign active_copy = status;
  bit enabled;

  output_check monitor(clk, data, flag, status);
  output_check net_monitor(clk, data + 2, net_flag, net_status);
  reactive_reader reader();
  initial if (enabled) begin
    output_check procedural_monitor(clk, data + 1, procedural_flag,
                                    procedural_status);
  end

  always @(posedge clk) begin
    active_flag = flag;
    observed_input = data;
  end
  always @(flag) if ($time > 0)
    $display("flag update time=%0t value=%0d", $time, flag);
  cover property (@(posedge clk) flag == 5)
    $display("observed time=%0t sampled=%0d", $time, $sampled(flag));

  initial begin
    #1 $display("initial=%0d procedural=%0d net=%0d status=%h",
                flag, procedural_flag, net_flag, status);
    #1 clk = 1;
    #1;
    $display("after=%0d procedural=%0d net=%0d old=%0d input=%0d active=%0d",
                flag, procedural_flag, net_flag, active_flag, observed_input,
                active_copy);
    $finish;
  end
endmodule

// CHECK: initial=5 procedural=5 net=5 status=xxxxxxxx
// CHECK-DAG: observed time=2 sampled=5
// CHECK-DAG: reactive time=2 value=5 status=117 active=xxxxxxxx
// CHECK-DAG: flag update time=2 value=17
// CHECK: after=17 procedural=18 net=19 old=5 input=17 active=117
