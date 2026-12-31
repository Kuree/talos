// REQUIRES: native-elf
// RUN: %target_clang -fPIC -shared %S/Inputs/net-delay-strength.c -I%resource_dir/include -o %t.so
// RUN: talos -O3 --vpi=read %s -sv_lib %t -o %t.exe
// RUN: %t.exe | FileCheck %s
// RUN: talos -O3 --vpi=read --execution-tier=bytecode %s -sv_lib %t -o %t.exe
// RUN: %t.exe | FileCheck %s

// vpiStrengthVal gives the strength of a net with a delay as of the value that
// it has, and not that of a drive that is still on its way (IEEE 1800-2023
// 28.16, 38.15).

`timescale 1ns/1ns
module top;
  logic v = 1, en = 1;
  wire #5 one;
  wire #(2, 3, 4) gate;
  trireg (small) #(2, 3) charge;
  assign (pull0, strong1) one = v;
  bufif1 (weak0, weak1) (gate, v, en);
  assign charge = en ? v : 1'bz;
  import "DPI-C" context function void strengths(input int now);

  initial begin
    #4 strengths($time);
    #2 v = 0;
    #1 strengths($time);
    #3 strengths($time);
    #2 strengths($time);
    en = 0;
    #3 strengths($time);
    #2 strengths($time);
  end
endmodule

// s0 and s1 are 1 << strength level (Table 28-7).
// CHECK:       4: one x 20/40 gate 1 8/8 charge 1 40/40
// CHECK-NEXT:  7: one 1 40/40 gate 1 8/8 charge 1 40/40
// CHECK-NEXT: 10: one 1 40/40 gate 0 8/8 charge 0 40/40
// CHECK-NEXT: 12: one 0 20/20 gate 0 8/8 charge 0 40/40
// CHECK-NEXT: 15: one 0 20/20 gate 0 8/8 charge 0 2/2
// CHECK-NEXT: 17: one 0 20/20 gate z 1/1 charge 0 2/2
