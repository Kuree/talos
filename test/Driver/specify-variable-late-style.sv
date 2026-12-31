// RUN: not talos -emit-sim %s -o %t 2>&1 | FileCheck %s

module dut(input wire a, output logic y);
  always @(a) y=a;
  specify
    (a=>y)=5;
    pulsestyle_ondetect y;
  endspecify
endmodule

// CHECK: error: declare pulsestyle_ondetect before the module path to 'y'
