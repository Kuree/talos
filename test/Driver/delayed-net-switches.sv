// RUN: talos -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos -O1 --native-scheduler=generic %s -o %t.generic
// RUN: %t.generic | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// IEEE 1800-2023 28.8, 28.16: a switch passes on the value of a net with a
// delay when the net takes it. A drive that returns to a net through a ring of
// switches is no second drive.
module top;
  logic d = 0, ring = 0, bus = 1'bz;
  bit on = 1;

  // A net with a delay between a drive and two switches.
  wire #3 net;
  wire mos, both, slow;
  assign net = d;
  nmos (mos, net, 1'b1);
  tran (both, net);
  nmos #2 (slow, net, 1'b1);

  // A ring of nets with delays and one drive.
  wire #2 a;
  wire #3 b;
  wire #4 c;
  assign a = ring;
  tran (a, b);
  tran (b, c);
  tran (c, a);

  // Two drives of different strengths and a switch that opens.
  wire #5 left;
  wire #2 right;
  assign left = 1'b1;
  assign (pull0, pull1) right = bus;
  tranif1 (left, right, on);

  int early;
  always @(mos or both) if ($time < 33) early++;

  initial begin
    #30;
    // CHECK: 0000 000 11
    $display("%b%b%b%b %b%b%b %b%b", net, mos, both, slow, a, b, c, left,
             right);
    early = 0;
    d = 1;
    ring = 1;
    bus = 0;
    on = 0;
    // CHECK-NEXT: 1110 100 10 0
    #4 $display("%b%b%b%b %b%b%b %b%b %0d", net, mos, both, slow, a, b, c,
                left, right, early);
    // CHECK-NEXT: 1111 111
    #4 $display("%b%b%b%b %b%b%b", net, mos, both, slow, a, b, c);
    // A pulse shorter than the delays reaches no net, and without a drive no
    // value stays in the ring.
    d = 0;
    #1 d = 1;
    ring = 1'bz;
    on = 1;
    // CHECK-NEXT: 1111 zzz 11
    #30 $display("%b%b%b%b %b%b%b %b%b", net, mos, both, slow, a, b, c, left,
                 right);
  end
endmodule
