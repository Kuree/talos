// RUN: %split-file %s %t
// RUN: cd %t && talos -O3 design.sv -o %t/run && %t/run
// RUN: FileCheck %s < %t/out.vcd
// RUN: cd %t && talos -O3 --execution-tier=bytecode design.sv -o %t/bc && %t/bc
// RUN: FileCheck %s < %t/out.vcd

// A repeat call restores temp even when the return value is unchanged
// (10.6.2). Only the waveform observes temp.
// CHECK: $var integer 32 [[TEMP:.]] f.temp
// CHECK: #0
// CHECK: b10001 [[TEMP]]
// CHECK: #2
// CHECK: b101010 [[TEMP]]
// CHECK: #3
// CHECK: b10001 [[TEMP]]

//--- design.sv
module top;
  int k = 17, x, dummy;
  function int f(int v);
    int temp;
    temp = v;
    unique case (v)
      17: return temp;
      default: return temp;
    endcase
  endfunction
  assign x = f(k);
  initial begin
    $dumpfile("out.vcd");
    $dumpvars;
    #1 force x = 99;
    #1 dummy = f(42);
    #1 release x;
    #1;
  end
endmodule
