// RUN: rm -rf %t && mkdir -p %t && %split-file %s %t
// RUN: cd %t && talos -O0 %t/bare.sv -o %t/bare_o0 && ./bare_o0 && FileCheck %s --check-prefix=BARE --input-file=%t/bare.vcd
// RUN: cd %t && talos -O3 %t/bare.sv -o %t/bare_o3 && ./bare_o3 && FileCheck %s --check-prefix=BARE --input-file=%t/bare.vcd
// RUN: cd %t && talos -O3 --two-state %t/bare.sv -o %t/bare_two && ./bare_two && FileCheck %s --check-prefix=BARE --input-file=%t/bare.vcd
// RUN: cd %t && talos -O3 --execution-tier=bytecode %t/bare.sv -o %t/bare_bc && ./bare_bc && FileCheck %s --check-prefix=BARE --input-file=%t/bare.vcd
// RUN: cd %t && talos -O0 %t/named.sv -o %t/named_o0 && ./named_o0 && FileCheck %s --check-prefix=NAMED --input-file=%t/named.vcd
// RUN: cd %t && talos -O3 %t/named.sv -o %t/named_o3 && ./named_o3 && FileCheck %s --check-prefix=NAMED --input-file=%t/named.vcd
// RUN: not talos -O3 %t/auto_err.sv -o %t/auto_err 2>&1 | FileCheck %s --check-prefix=AUTOERR

// Bare `$dumpvars` dumps unused static arguments of package and module
// functions without VPI, and `$dumpvars` may name a static formal argument
// directly while still refusing automatic formals (IEEE 1800-2023 13.4.2,
// 21.7.1.2).

// BARE-DAG: $var integer 32 [[IXX:[^ ]+]] ix.x [31:0] $end
// BARE-DAG: $var integer 32 [[PFX:[^ ]+]] p::f.x [31:0] $end
// BARE: #1
// BARE-DAG: b1 [[IXX]]
// BARE-DAG: b1101 [[PFX]]
// BARE: #2
// BARE-DAG: b11 [[IXX]]

// NAMED: $scope module top $end
// NAMED-NEXT: $var integer 32 [[NX:[^ ]+]] ix.x [31:0] $end
// NAMED-NEXT: $upscope $end
// NAMED: #0
// NAMED: b0 [[NX]]
// NAMED: #1
// NAMED: b1 [[NX]]
// NAMED: #2
// NAMED: b11 [[NX]]

// AUTOERR: error: expected module or variable name

//--- bare.sv
`timescale 1ns/1ns
package p;
  function int f(input int x);
    f = 9;
  endfunction
endpackage
module top;
  function int ix(int x);
    return 1;
  endfunction
  bit [3:0] a = 2;
  bit y;
  int r;
  initial begin
    $dumpfile("bare.vcd");
    $dumpvars;
    #1 y = a[ix(1)];
       r = p::f(13);
    #1 a = 0;
       y = a[ix(3)];
    #1;
  end
endmodule

//--- named.sv
`timescale 1ns/1ns
module top;
  function int ix(int x);
    return x;
  endfunction
  bit [3:0] a = 2;
  bit y;
  initial begin
    $dumpfile("named.vcd");
    $dumpvars(0, top.ix.x);
    #1 y = a[ix(1)];
    #1 y = a[ix(3)];
    #1;
  end
endmodule

//--- auto_err.sv
module top;
  task automatic t(input int x);
    $dumpvars(0, x);
  endtask
  initial t(1);
endmodule
