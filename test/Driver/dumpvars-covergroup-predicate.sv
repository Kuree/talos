// RUN: mkdir -p %t && cd %t && talos %s -o sim && ./sim | FileCheck %s
// RUN: FileCheck %s --check-prefix=VCD --input-file=%t/cg.vcd
// RUN: cd %t && talos --execution-tier=bytecode %s -o bc && ./bc | FileCheck %s
// RUN: FileCheck %s --check-prefix=VCD --input-file=%t/cg.vcd

// The result and argument change while the event tests its iff (19.3).
`timescale 1ns/1ns
module top;
  int n = 2;
  bit clk;
  function int value(int x);
    return x;
  endfunction
  covergroup cg @(posedge clk iff (value(n) > 0));
    cp: coverpoint n { bins two = {2}; }
  endgroup
  cg c = new;
  initial begin
    $dumpfile("cg.vcd");
    $dumpvars;
    #2 clk = 1;
    #1 $display("%0.0f", c.get_coverage());
  end
endmodule
// CHECK: 100
// VCD: $var integer 32 [[R:[^ ]+]] value.value [31:0]
// VCD: #2
// VCD: b10 [[R]]
