// RUN: talos -O3 %s -o %t.exe
// RUN: %t.exe | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// A net takes the strength of its drivers together with their value, after its
// delay (IEEE 1800-2023 21.2.1.4, 28.16). A force, a release (10.6.2) and the
// start of charge storage (28.16.2) take effect at once.

`timescale 1ns/1ns
module top;
  logic v, en, both;
  int lag;
  wire #5 one;
  wire #(2, 3, 4) gate;
  wire #5 two;
  wire #lag late;
  wire [1:0] #5 bits;
  trireg (small) #(2, 3, 8) charge;
  assign (pull0, strong1) one = v;
  bufif1 (weak0, weak1) (gate, v, en);
  assign (weak0, weak1) two = v;
  assign (strong0, strong1) two = both ? v : 1'bz;
  assign (pull0, strong1) late = v;
  assign (pull0, weak1) bits = {v, ~v};
  assign charge = en ? v : 1'bz;

  task show(int delay);
    #delay $display("%0d: %v %v %v %v %v%v %v", $time, one, gate, two, late,
                    bits[1], bits[0], charge);
  endtask

  initial begin
    v = 1; en = 1; both = 0; lag = 5;
    $monitor("%0d one %v", $time, one);
    show(4);
    show(6);
    v = 0; show(1);
    show(1);
    show(2);
    show(6);
    v = 1; #1 v = 0; // the delays remove this pulse
    show(8);
    both = 1; show(1);
    force one = 1; show(1);
    release one; show(1);
    en = 0; show(3);
    show(4);
    show(6); // the charge has decayed
    $finish;
  end
endmodule

// CHECK:      0 one 56X
// CHECK-NEXT: 4: 56X We1 StX 56X 53X53X St1
// CHECK-NEXT: 5 one St1
// CHECK-NEXT: 10: St1 We1 We1 St1 We1Pu0 St1
// CHECK-NEXT: 11: St1 We1 We1 St1 We1Pu0 St1
// CHECK-NEXT: 12: St1 We1 We1 St1 We1Pu0 St1
// CHECK-NEXT: 14: St1 We0 We1 St1 We1Pu0 St0
// CHECK-NEXT: 15 one Pu0
// CHECK-NEXT: 20: Pu0 We0 We0 Pu0 Pu0We1 St0
// CHECK-NEXT: 29: Pu0 We0 We0 Pu0 Pu0We1 St0
// CHECK-NEXT: 30: Pu0 We0 We0 Pu0 Pu0We1 St0
// CHECK-NEXT: 30 one Su1
// CHECK-NEXT: 31: Su1 We0 We0 Pu0 Pu0We1 St0
// CHECK-NEXT: 31 one Pu0
// CHECK-NEXT: 32: Pu0 We0 We0 Pu0 Pu0We1 St0
// CHECK-NEXT: 35: Pu0 We0 St0 Pu0 Pu0We1 Sm0
// CHECK-NEXT: 39: Pu0 HiZ St0 Pu0 Pu0We1 Sm0
// CHECK-NEXT: 45: Pu0 HiZ St0 Pu0 Pu0We1 SmX
