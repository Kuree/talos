// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// IEEE 1800-2023 9.4.2, 9.4.2.1, 9.4.2.3, 14.10: a process waits for a clocking
// block event and other events, and makes an evaluation of an iff condition
// itself, as that may control a process. If the condition is false, it still
// resumes at the block event of this time step, or for another event before
// that. An event that has resumed it already isn't lost.

module refused(input process other);
  bit clk, trig, checked;
  clocking cb @(posedge clk); endclocking
  function automatic bit refuse();
    other.resume();
    checked = 1;
    return 0;
  endfunction
  initial @(cb or posedge trig iff refuse())
    $display("refused: %0t checked=%b", $time, checked);
  initial begin #2 clk = 1; trig = 1; end
endmodule

module occurred(input process other);
  bit clk, trig, data;
  clocking cb @(posedge clk); endclocking
  function automatic bit refuse(); other.resume(); return 0; endfunction
  initial @(cb or posedge data or posedge trig iff refuse())
    $display("occurred: %0t", $time);
  initial begin #2 data = 1; trig = 1; end
endmodule

module top;
  process other;
  refused a(other);
  occurred b(other);
  initial begin other = process::self(); #20; end
endmodule

// CHECK-DAG: refused: 2 checked=1
// CHECK-DAG: occurred: 2
