// RUN: %talos -O3 --vpi=off --debug-check-wakeups %s -o %t && %t | FileCheck %s

// The nonblocking trigger hands the rest of the time step over to the runtime,
// which then runs the process with the wait statement to its end. That process
// has no body in the compiled schedule, so the check has nothing to report when
// it returns (IEEE 1800-2023 4.5, 9.4.2).

// CHECK: q=05
module top;
  bit clk, kick, go;
  bit [7:0] q;
  event e;
  export "DPI-C" function read_q;
  function int read_q();
    return q;
  endfunction
  always #5 clk = ~clk;
  always @(posedge kick) begin
    q <= 5;
    go = 1;
  end
  initial begin
    wait (go);
    ->> e;
  end
  initial begin
    #2 kick = 1;
    #1 $display("q=%h", q);
    $finish(0);
  end
endmodule
