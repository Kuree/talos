// RUN: talos -O3 --native-scheduler=eval %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// A port of a queue or dynamic array type and a process that waits for a
// change in one leave the rest of the design in the native eval schedule, and
// run in the order that the values need (IEEE 1800-2023 4.6, 23.3.3.2).

module source (
    output int list[$],
    output int sized[],
    input bit clk
);
  int count = 0;
  always @(posedge clk) begin
    count <= count + 1;
    if (count % 3 == 0) list.push_back(count);
    if (count % 4 == 0) sized = '{count, count + 1};
  end
endmodule

module sink (
    input int list[$],
    input int sized[],
    output int sum
);
  int size;
  always_comb size = list.size();
  always_comb sum = size * 1000 + sized.sum();
endmodule

module top;
  bit clk;
  int list[$], sized[], sum, state, next;
  source from (list, sized, clk);
  sink into (list, sized, sum);
  always_comb next = state + sum;
  always @(negedge clk) state <= next;
  initial begin
    repeat (10) begin
      #5 clk = 1;
      #5 clk = 0;
    end
    // CHECK: 4 17 4017 22074
    #1 $display("%0d %0d %0d %0d", list.size(), sized.sum(), sum, state);
    $finish(0);
  end
endmodule
