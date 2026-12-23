// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// IEEE 1800-2023 14.3, 25.5.4: the clock and the signals of a clocking block
// may be ports of a modport whose expressions name parts of a variable. Two
// parts of one variable are two signals.
interface ifc;
  logic [1:0] clocks = 0;
  logic [15:0] data = 16'h0123;
  logic [15:0] result = 0;
  struct { int count; } state = '{5};
  int words[2] = '{1, 2};
  modport high(input .clk(clocks[1]), input .part(data[11:4]),
               input .low(data[3:0]), input .count(state.count),
               input .word(words[1]), output .out(result[7:0]));
  modport low(input .clk(clocks[0]), input .part(data[3:0]),
              output .out(result[15:8]));
endinterface

module high_user(ifc.high port);
  default clocking cb @(posedge port.clk);
    input part = port.part, low = port.low, count = port.count,
          word = port.word;
    input #0 now = port.low;
    input sum = port.part + port.count;
    output out = port.out;
  endclocking
  always @(cb) begin
    $display("%0t high %h %h %0d %0d %h %h", $time, cb.part, cb.low, cb.count,
             cb.word, cb.now, cb.sum);
    cb.out <= cb.part;
  end
  always @(cb.low) $display("%0t changed %h", $time, cb.low);
endmodule

module low_user(ifc.low port);
  clocking cb @(posedge port.clk);
    input part = port.part;
    output out = port.out;
  endclocking
  always @(cb) begin
    $display("%0t low %h", $time, cb.part);
    cb.out <= cb.part + 1;
  end
endmodule

module top;
  ifc bus();
  high_user first(bus);
  low_user second(bus);
  initial begin
    #5 bus.clocks[0] = 1;
    #5 bus.clocks[1] = 1;
    bus.data = 16'hfed4;
    bus.state.count = 6;
    #1 $display("%h", bus.result);
    #4 bus.clocks = 0;
    #5 bus.clocks[1] = 1;
    #5 bus.clocks[0] = 1;
    #1 $display("%h", bus.result);
  end
endmodule

// CHECK: 5 low 3
// CHECK-DAG: 10 changed 3
// CHECK-DAG: 10 high 12 3 5 2 4 00000017
// CHECK: 0412
// CHECK-DAG: 20 changed 4
// CHECK-DAG: 20 high ed 4 6 2 4 000000f3
// CHECK: 25 low 4
// CHECK-NEXT: 05ed
