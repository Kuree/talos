// RUN: %split-file %s %t
// RUN: not talos -O3 %t/direct.sv -o %t/direct 2>&1 | FileCheck %s
// RUN: not talos -O3 %t/fallthrough.sv -o %t/fallthrough 2>&1 | FileCheck %s
// RUN: not talos -O3 %t/named.sv -o %t/named 2>&1 | FileCheck %s --check-prefix=NAMED
// NAMED: error: function 'latency' writes its static result in a covergroup event

// A covergroup clocking event cannot call a static function that reads its
// saved return value (IEEE 1800-2023 13.4.1, 13.4.2, 19.5).
// CHECK: error: This covergroup event cannot read the saved return value of latency

//--- direct.sv
module top;
  bit clk;
  int n = 2;
  function int latency(input int x);
    if (x > 0) return x;
    return latency;
  endfunction
  covergroup cg @(posedge clk iff (latency(n) > 0));
    v: coverpoint n { bins two = {2}; }
  endgroup
  cg c = new;
  initial begin
    #1 clk = 1;
    #1;
  end
endmodule

//--- fallthrough.sv
module top;
  bit clk;
  int n = 2;
  function int latency(input int x);
    if (x > 0) return x;
  endfunction
  covergroup cg @(posedge clk iff (latency(n) > 0));
    v: coverpoint n { bins two = {2}; }
  endgroup
  cg c = new;
  initial begin
    #1 clk = 1;
    #1;
  end
endmodule

//--- named.sv
module top;
  bit clk;
  int n = 2;
  function int latency(int x); latency = x; endfunction
  covergroup cg @(posedge clk iff (latency(n) > 0));
    v: coverpoint n;
  endgroup
  cg c = new;
endmodule
